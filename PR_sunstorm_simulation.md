# SunStorm Simulator Framework (`sunstorm_simulator`)

This document describes the **SunStorm Simulation Framework** in `sunstorm_simulator/`. It provides a discrete-event simulator for SunStorm distributed concurrency control, matching Algorithm 4.1 from the SunStorm paper.

---

## 1. Overview

The simulator measures abort rates (for initial attempts and retries), transaction latencies, and stability convergence across geo-distributed regions.

### Main Features
- **Paper Alignment**: Implements multi-version snapshot isolation and serializability checks from Algorithm 4.1.
- **Home Region Assignment**: Supports fixed home regions per category or random home region assignment (`"home_region_id": "random"`).
- **Event-Driven Execution**: Simulates phase delays including local reads, local writes, local checks, and remote 2-phase checks over WAN round-trip times ($t_{\text{WRTT}}$).
- **Stopping Criteria**: Checks per-category stability and abort rate saturation using sliding windows with minimum transaction counts per category.
- **Batch Evaluator**: Runs workload sweeps from easiest to hardest, skipping completed runs and pruning configurations that follow saturated workloads.

### Why Per-Region Status Tracking (`status_known_to_region[r]`) is Required
In geo-distributed systems, state transitions do not occur instantaneously across all regions due to WAN latency ($0.5 \times t_{\text{WRTT}}$):
1. **Asynchronous Abort & Prepare Awareness**: When a transaction aborts or prepares in region $R_1$, other participant regions $R_2, R_3$ do not know this immediately. During the $0.5 \times t_{\text{WRTT}}$ propagation window, region $R_2$ perceives the transaction state locally via `status_known_to_region[R_2]`.
2**Local Lock Cleanup**: Storing status per region allows region $r$ to release key locks locally as soon as an abort is known in region $r$, while other regions maintain their local locks until WAN notifications arrive.

---

## 2. Transaction Lifecycle and Event Flow

Transactions pass through an event queue ordered by simulation time ($t_{\text{now}}$):

```
   [TxnArrival]
        │
        ▼ ( + 0.5 * t_read )
[RequestRead_Local]  ──► cc.RequestRead_Local(txn)
        │
        ▼ ( + 0.5 * t_read + t_compute )
[RequestWrite_Local] ──► cc.RequestWrite_Local(txn)
        │
        ▼ ( + 1.0 ms )
[RequestCommit_Local] ──► cc.RequestCommit_Local(txn)
        │
        ├─────────────────────────────────────────┐
        │ (If Single-Region)                      │ (If Multi-Region)
        ▼                                         ▼ ( + 0.5 * t_WRTT )
   cc.Commit()                           [RequestCommit_Remote] ──► cc.RequestCommit_Remote(txn)
        │                                         │
        ▼                                         ▼ ( + 0.5 * t_WRTT )
 [Transaction Done]                           cc.Commit()
                                                  │
                                                  ▼
                                          [Transaction Done]
```

### Event Descriptions
1. `TxnArrival`:
    - Creates a transaction $T$ or schedules a retry.
    - Pushes the next arrival at $t_{\text{now}} + (1000 / \text{TPS})\text{ ms}$.
    - Schedules `RequestRead_Local` after $0.5 \times t_{\text{read}}$.

2. `RequestRead_Local`:
    - Calls `cc.RequestRead_Local(txn, t_now)`. Takes a read snapshot of version timestamps and records read-write ($R \rightarrow W$) conflicts. The snapshot is the *current one for local keys, and the async one with a 0.5 WRTT delay for keys of other regions*.
    - Schedules `RequestWrite_Local` after $0.5 \times t_{\text{read}} + t_{\text{compute}}$.

3. `RequestWrite_Local`:
    - Calls `cc.RequestWrite_Local(txn, t_now)` to mark RW conflicts.
    - Schedules `RequestCommit_Local` after $1.0\text{ ms}$.

4. `RequestCommit_Local`:
   - Calls `cc.RequestCommit_Local(txn)` for local verification (`VerifyNoDangerousStructures`).
   - If verification passes at home region $R_{\text{home}}$, sets `txn->status_known_to_region[R_home] = PREPARED`.
   - For any transaction aborted during verification, `ProcessAbortedTransactions` processes retries and abort notifications.
   - If $T$ is single-region (`!txn->is_multi_region`) and verification passes:
     - Sets global status `txn->status = PREPARED`.
     - Calls `cc.Commit(txn, t_now)`, updates key write timestamps, releases locks, and sets `txn->end_timestamp = t_now + t_write`.
   - If $T$ is multi-region (`txn->is_multi_region`) and passes local verification:
     - Schedules `RequestCommit_Remote` after $0.5 \times t_{\text{WRTT}}$ (the time for the commit request to reach remote participant regions).

5. `RequestCommit_Remote`:
   - Multi-region transaction is sent to remote participant regions for serializability validation.
   - For each non-home participant region $r$, `RequestCommit_Remote` invokes the private helper `RequestCommit_RemoteRegion(txn, r, t_now, aborted_txns_map)`:
     - Registers read/write attempts in region $r$.
     - Evaluates per-region async snapshot validity via `VerifyValidAsyncSnapshotPerRegion(txn, r)` (throws `std::runtime_error` if snapshot metadata is missing). If a snapshot timestamp violation is detected in region $r$, `txn` is aborted in region $r$ only (`status_known_to_region[r] = ABORTED`).
     - Evaluates dangerous serializability structures in region $r$ via `VerifyNoDangerousStructures(txn, r)`, checking conflicts strictly against `status_known_to_region[r]`.
     - If both checks pass for region $r$, sets `txn->status_known_to_region[r] = PREPARED`.
   - If any region aborts during verification, `ProcessAbortedTransactions` handles retries and abort propagation:
     - **Retry Delay**: If home region $R_{\text{home}} \in R_{\text{abort}}$, the retry is scheduled immediately after $1.0\text{ ms}$. If $R_{\text{home}} \notin R_{\text{abort}}$, the retry is scheduled after $0.5 \times t_{\text{WRTT}} + 1.0\text{ ms}$ because $0.5 \times t_{\text{WRTT}}$ is the time it takes for the home region to be notified about the remote abort so it can schedule the retry.
     - **Single-Region Abort**: Calls `cc.Abort(txn)` immediately at $t_{\text{now}}$.
     - **Multi-Region Abort**: Schedules a single `Abort` event at $t_{\text{now}} + 0.5 \times t_{\text{WRTT}}$, which calls global `cc.Abort(txn)`.
   - If all regions set `status_known_to_region[r] = PREPARED`, `RequestCommit_Remote` sets global status `txn->status = PREPARED` and schedules `Commit` after $0.5 \times t_{\text{WRTT}}$ (the time for votes to reach all participant regions).

6. `Abort`:
   - Fires $0.5 \times t_{\text{WRTT}}$ after a multi-region abort decision.
   - Calls `cc.Abort(txn)`, marking global `status = ABORTED` and `status_known_to_region[r] = ABORTED` across all regions, clearing conflict graph edges, and releasing all locks.

7. `Commit`:
   - Fires $0.5 \times t_{\text{WRTT}}$ after `RequestCommit_Remote` when all participant regions voted `PREPARED`.
   - Calls `cc.Commit(txn, t_now)`, sets global `status = COMMITTED` and `status_known_to_region[r] = COMMITTED` across all regions, updates key write timestamps, and releases all locks.

---

## 3. Concurrency Control (Algorithm 4.1)

`ConcurrencyController` manages conflict tracking, verification, and state transitions.

### Strict Global vs. Regional Transaction States
- **Global Status Control**: Only `cc.Commit(txn, t_now)` and `cc.Abort(txn)` are permitted to modify global `txn->status`.
  - `cc.Commit(txn, t_now)` sets `txn->status = COMMITTED`.
  - `cc.Abort(txn)` sets `txn->status = ABORTED`.
- **Regional Status Control**: All intermediate functions (`RequestCommit_Local`, `RequestCommit_RemoteRegion`, `abortTxnInRegion`) strictly modify `txn->status_known_to_region[r]` for target region $r$.
- **Private Encapsulation**: Internal methods (`releaseLocksInRegion`, `releaseLocks`, `VerifyValidAsyncSnapshotPerRegion`, `VerifyNoDangerousStructures`, `RequestCommit_RemoteRegion`, `abortTxnInRegion`) are kept private within `ConcurrencyController`.

### Transaction States
- `ACTIVE`: Reading or writing keys locally in a region.
- `PREPARED`: Verification passed in a region (or globally for commit).
- `COMMITTED`: Global status set by `cc.Commit(txn, t_now)`.
- `ABORTED`: Global status set by `cc.Abort(txn)`.

### Verification Rules (`VerifyNoDangerousStructures`)
Verification checks conflict edges in target region $r$, evaluated strictly against `status_known_to_region[r]`:

1. **Multi-Region Reader Rule**:
   If there is an incoming conflict $b \rightarrow T$ where $b$ is `PREPARED` in region $r$ and at least one of $\{b, T\}$ is multi-region, abort $T$ in region $r$.

2. **Chain Check Rule ($a \rightarrow b \rightarrow T$)**:
   If $T$ has an incoming conflict $b \rightarrow T$ and $b$ has an incoming conflict $a \rightarrow b$:
    - If $b$ is `PREPARED` or `COMMITTED` in region $r$, abort $T$ in region $r$.
    - If $b$ is `ACTIVE` in region $r$, abort $b$ in region $r$.

3. **Multi-Region Writer Rule ($T \rightarrow d$)**:
   If $T$ has an outgoing conflict $T \rightarrow d$ where $d$ is `PREPARED` or `COMMITTED` in region $r$ and at least one of $\{T, d\}$ is multi-region, abort $T$ in region $r$.

---

## 4. Simulation Stopping Criteria and Statuses

The simulation evaluates two specific abort metrics over time to determine when to stop:

```
                      ┌────────────────────────────────────────┐
                      │    Discrete Event Simulation Loop      │
                      └───────────────────┬────────────────────┘
                                          │
                  ┌───────────────────────┼───────────────────────┐
                  ▼                       ▼                       ▼
         [Saturation Check]       [Stability Check]       [Timeout Cutoff]
                  │                       │                       │
      Rate > 0.99 over 1000ms?    Trends Non-Increasing?  t > t_maxCutoff?
                  │                       │                       │
                 YES                     YES                     YES
                  │                       │                       │
                  ▼                       ▼                       ▼
          ABORT_SATURATED             CONVERGED             NOT_CONVERGED
```

### Abort Metrics Evaluated
1. **Saturation Abort Rate**:
   Refers to the **1st-attempt abort rate** calculated over the last $1000\text{ms}$ window:
   $$\text{SaturationAbortRate} = \frac{\text{1st-attempt aborted transactions in window}}{\text{Total 1st-attempt transactions completed in window}}$$
   If this 1st-attempt abort rate exceeds $99\%$ ($> 0.99$) across all categories, the workload is considered saturated.

2. **Stability Abort Rate Trend**:
   Refers to the **time-series trend of the 1st-attempt abort rate** per category over a sliding stability window ($5000\text{ms}$).
    - 1st-attempt transactions are grouped into $100\text{ms}$ time buckets.
    - For each category, a time-aware linear regression computes the slope $m$ of the 1st-attempt abort rate over time.
    - If the slope $m \le 0$ (indicating the 1st-attempt abort rate is stable or decreasing, not significantly increasing), stability is established.

### Final Status Definitions
1. `CONVERGED`:
    - The 1st-attempt abort rate trend is non-increasing ($m \le 0$) across all workload categories.
    - At least $N_{\text{min}} = 5$ 1st-attempt transactions have completed per category within the stability window.

2. `ABORT_SATURATED`:
    - The 1st-attempt abort rate exceeds $99\%$ over the last $1000\text{ms}$ window.
    - At least $N_{\text{sat}} = 25$ 1st-attempt transactions have completed per category within the window.

3. `NOT_CONVERGED`:
    - The simulation reached the maximum dynamic cutoff time without achieving stability or saturation:
      $$t_{\text{maxCutoff}} = \max\left(\frac{1000}{\text{TPS}}, 50\right) \text{ seconds}$$

---

## 5. Batch Evaluation and Pruning

The `sunstorm_eval_batch` tool runs workload directories:

1. **Ordering**: Sorts workloads by TPS (ascending), multi-region percentage (ascending), and hot key count (descending).
2. **Resuming**: Reads `sunstorm_simulation_status.csv` and skips completed workloads.
3. **Pruning**: Automatically marks workloads as `ABORT_SATURATED` if an easier workload has already saturated.
