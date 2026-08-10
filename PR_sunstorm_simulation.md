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
    - Calls `cc.RequestRead_Local(txn, t_now)`. Takes a read snapshot of version timestamps and records read-write ($R \rightarrow W$) conflicts. The snapshot is the *current one for local keys, and the async one with a 0.5 WRTT delay for keys of other regions*
    - Schedules `RequestWrite_Local` after $0.5 \times t_{\text{read}} + t_{\text{compute}}$.

3. `RequestWrite_Local`:
    - Calls `cc.RequestWrite_Local(txn, t_now)` to mark RW conflicts
    - Schedules `RequestCommit_Local` after $1.0\text{ ms}$.

4. `RequestCommit_Local`:
    - Calls `cc.RequestCommit_Local(txn)` for local verification (`VerifyNoDangerousStructures`).
    - If $T$ aborts, reschedules a retry after $1.0\text{ ms}$.
    - If $T$ is single-region (`!txn->is_multi_region`) and verification passes:
        - Sets status to `PREPARED`.
        - Calls `cc.Commit(txn, t_now)`, updates key write timestamps, releases locks, and sets `txn->end_timestamp = t_now + t_write`.
    - If $T$ is multi-region (`txn->is_multi_region`) and passes local verification:
        - Schedules `RequestCommit_Remote` after $0.5 \times t_{\text{WRTT}}$ (0.5 WRTT is the time it takes for the commit request to reach othe other regions)

5. `RequestCommit_Remote`:
    - This is the part where the multi-region transaction is sent to all remote, involved regions for serializability validation
    - Calls `cc.RequestCommit_Remote(txn, t_now)` for 2nd-phase verification at remote participant regions.
    - If verification passes, sets status to `PREPARED` and schedules `Commit` after $0.5 \times t_{\text{WRTT}}$. (0.5 WRTT is the time it takes for the votes of each region to reach all other involved regions, so the votes can be counted)

7. `Commit`:
    - Calls `cc.Commit(txn, t_now)`, sets status to `COMMITTED`, updates key write timestamps, and releases all locks.

---

## 3. Concurrency Control (Algorithm 4.1)

`ConcurrencyController` manages conflict tracking and verification.

### Transaction States
- `ACTIVE`: Reading or writing keys locally.
- `PREPARED`: Verification passed and ready to commit.
- `COMMITTED`: Updates written to the database.
- `ABORTED`: Aborted due to a serializability conflict.

### Verification Rules (`VerifyNoDangerousStructures`)
Verification checks conflict edges in the target region:

1. **Multi-Region Reader Rule**:
   If there is an incoming conflict $b \rightarrow T$ where $b$ is `PREPARED` and at least one of $\{b, T\}$ is multi-region, abort $T$.

2. **Chain Check Rule ($a \rightarrow b \rightarrow T$)**:
   If $T$ has an incoming conflict $b \rightarrow T$ and $b$ has an incoming conflict $a \rightarrow b$:
    - If $b$ is `PREPARED` or `COMMITTED`, abort $T$.
    - If $b$ is `ACTIVE`, abort $b$.

3. **Multi-Region Writer Rule ($T \rightarrow d$)**:
   If $T$ has an outgoing conflict $T \rightarrow d$ where $d$ is `PREPARED` or `COMMITTED` and at least one of $\{T, d\}$ is multi-region, abort $T$.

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
