# Pull Request: Add CockroachDB Discrete Event Simulation Framework (`cockroach_simulation`)

## Summary

This Pull Request introduces the **CockroachDB Discrete Event Simulation Framework** (`cockroach_simulation`) to the repository.

The simulation accurately models CockroachDB's Serializable Snapshot Isolation (SSI) protocol and multi-region transaction execution layer based on the published architecture (Taheri et al., SIGMOD / CockroachDB Transaction Layer):
* **MVCC Versioning & Intent Locks**: Distinguishes committed MVCC history from uncommitted write intents, enforcing at most **1 active write intent per key**.
* **Clock Error Distribution & Initial Commit Timestamp**: Models physical clock offset between nodes by sampling a discrete clock error distribution (`clock_uncertainty_ms_epsilon`), initializing transaction commit timestamps to $T_{\text{commit}} = T_{\text{start}} + \epsilon_{\text{sampled}}$ on dispatch and retry.
* **Clock Uncertainty & Timestamp Pushing**: Models hybrid logical clock (HLC) uncertainty windows $[T_{\text{read}}, T_{\text{read}} + \text{MaxOffset}]$ and pushes transaction commit timestamps upon encountering newer writes.
* **Read Refreshes**: Validates that keys read prior to a timestamp push (`successfully_read_keys`) have not been updated in the push interval $(T_{\text{old}}, T_{\text{new}}]$, avoiding full transaction restarts.
* **Wait-For Graph Deadlock Detection**: Dynamically maintains a directed Wait-For Graph (WFG) on Write-Write (WW) conflicts and performs cycle detection to abort deadlock victims.
* **Per-Key Write Intent Dispatch & Deadlock Modeling**: Dispatches write requests per key with earlier home region arrival ($0.5 \times \text{WRTT}$ earlier than remote), capturing realistic distributed interleavings and deadlocks when concurrent transactions access overlapping keys in opposite order.
* **Parallel Commits & STAGING State**: Transitions transactions to `STAGING` upon making the commit decision, immediately returning to the client and asynchronously resolving write intents ($0.5 \times \text{WRTT}$ for remote writes, $0\text{ ms}$ for local writes).
* **Lock Utilisation Calculator**: Analytically computes per-table, per-region write lock utilisation based on the `write_intent_stored` phase latency.

---

## Architectural Overview

```
                      +------------------------------------------+
                      |         JSON Workload Loader             |
                      |              (Workload.h)                |
                      +--------------------+---------------------+
                                           |
                                           v
+------------------------+    +------------+------------+    +-----------------------+
|  Lock Utilisation      |    | Discrete Event Engine   |    | Concurrency Control   |
|  Analytical Calculator |    |      (Simulator.h)      |    | & MVCC Key Table      |
| (LockUtilisationCalc)  |    +------------+------------+    | (ConcurrencyControl)  |
+------------------------+                 |                 +-----------+-----------+
                                           |                             |
                                           v                             v
                      +--------------------+---------------------+ +-----+-----------------+
                      |      Statistical Analysis & CSV          | | Deadlock Detector   |
                      |     (SimulationResult.h / batch)         | | (Wait-For Graph WFG)|
                      +------------------------------------------+ +---------------------+
```

---

## Core Framework Components

### 1. Domain Data Models & Workload Processing
* **`Database.h`, `Table.h`, `Key.h`**: Defines database topology, regional partitioning, table schemas, and unique key representations (`table_name`, `region`, `key_index`).
* **`TxnTableDataAccessPattern.h`, `TxnCategory.h`**: Defines regional and global access patterns, category weights, and phase latencies (`no_contention_phase_1`, `read_timestamp_marked`, `write_intent_stored`, `no_contention_phase_2`).
* **`Transaction.h`**: Encapsulates transaction lifecycle state (`ACTIVE`, `STAGING`, `COMMITTED`, `ABORTED`), HLC timestamps (`start_timestamp`, `commit_timestamp`, `uncertainty_window_end_ms_`), retry counters, target key sets (`read_keys`, `write_keys`), and successfully completed reads (`successfully_read_keys`). Initial commit timestamp is set upon dispatch and retry as $T_{\text{commit}} = T_{\text{start}} + \epsilon_{\text{sampled}}$.
* **`Workload.h`**: Loads JSON workload specifications, models Poisson arrival processes at configured TPS, samples categories by weight, and generates transaction instances.
  - **Clock Error Distribution (`ClockErrorPattern`)**: Reads the discrete clock error pattern array (`clock_uncertainty_ms_epsilon`) from `config.json` (or workload JSON) in the exact same format as the Spanner analytical model (`[{"value": X, "prob": Y}, ...]`), asserts $\sum \text{prob} = 1.0 \pm 10^{-6}$, and randomly samples clock errors $\epsilon_{\text{sampled}}$ when initializing transactions. Passing a clock error distribution is mandatory in `Workload` constructors.

---

### 2. Concurrency Controller & MVCC Subsystem (`ConcurrencyController.h`, `ConcurrencyController.cpp`)
* **Key Storage Model (`KeyData`)**:
  - `mvcc_history`: Sorted map of committed write versions (`timestamp -> value`).
  - `active_write_intent`: Pointer to at most one active transaction holding an uncommitted write intent on the key.
  - `latest_read_timestamp`: Tracks the highest read timestamp recorded on the key for RW anti-dependency tracking.
* **Read Protocol (`RequestRead`) - Globally Dispatched, Regionally Evaluated**:
  - **Global Dispatch**: A transaction's read phase issues a unified global `RequestRead(txn)` request covering its full `read_keys` set across all involved partitions/regions.
  - **Per-Region Evaluation (`RequestRead(txn, region_id)`)**: The concurrency controller partitions `read_keys` by `region_id` and evaluates each region independently against local key state:
    - **Uncertainty Window & Pushes**: Checks committed `mvcc_history` and `active_write_intent` in each region within the uncertainty window $(T_{\text{read}}, T_{\text{read}} + \text{MaxOffset}]$. If a newer write exists, records `READ_REFRESH_NEEDED_FOR_READ` along with the candidate push timestamp.
    - **Eager Latest Read Timestamp Update**: If **no read refresh is needed in a region**, `latest_read_timestamp` is **already updated** for all keys in that region ($\max(\text{latest\_read\_timestamp}, T_{\text{read}})$), establishing anti-dependency protection immediately—even if the transaction subsequently stalls on write intents.
    - **Intent Stalls**: If an active write intent exists with $T_{\text{intent}} < T_{\text{read}}$, records the read dependency and tracks regional blockers in `read_blocked_txns_`.
  - **Global Aggregation & Outcome Resolution**:
    1. **Priority 1 (Read Refresh Needed)**: If any region triggers an uncertainty push, the global request returns `READ_REFRESH_NEEDED_FOR_READ` with the maximum pushed timestamp $\max(T_{\text{pushed}})$ across all affected regions.
    2. **Priority 2 (Stalled Reader)**: If no push is needed but at least one region is blocked on an active write intent, returns `std::nullopt`, keeping the transaction suspended until all regional blockers resolve and trigger a global re-evaluation.
    3. **Priority 3 (Read Success)**: If all regional reads succeed without conflicts, populates `txn->successfully_read_keys` and returns `READ_SUCCESS`.
* **Write Protocol (`RequestWrite`) - Per-Key Dispatch & Deadlock Modeling**:
  - **Per-Key Dispatch Rationale**: Write intent requests are dispatched individually **per key** rather than in batch. This models real-world distributed interleavings: when concurrent transactions write to the same set of keys (e.g., $K_1$ and $K_2$), their write intent requests may arrive in opposite orders at the respective range leaseholders ($T_1$ acquiring $K_1$ first while $T_2$ acquires $K_2$ first), naturally producing distributed cycles and deadlocks in the Wait-For Graph.
  - **Asymmetric Regional Network Latencies**: For multi-region transactions, write intent requests to leaseholders in the transaction's home region arrive **$0.5 \times \text{WRTT}$ earlier** than to remote regions ($\text{arrival\_delay} = \text{marked\_delay} - 0.5 \times \text{WRTT}$), accurately modeling WAN propagation delays and realistic distributed race conditions across regions.
  - **Random Network Jitter**: Each `REQUEST_WRITE_INTENT` event is scheduled with a uniformly distributed random delay $\in [0, 4]\text{ ms}$, introducing realistic physical variance and key interleavings among concurrent write requests.
  - **Conflict Checks**:
    - **RW Conflict**: If `latest_read_timestamp > txn->commit_timestamp` or a committed write exists at a higher timestamp $\rightarrow$ pushes timestamp and triggers `READ_REFRESH_NEEDED_FOR_WRITE`.
    - **WW Conflict**: If an uncommitted `active_write_intent` already exists on the key $\rightarrow$ registers a directed edge $T_{\text{req}} \rightarrow T_{\text{holder}}$ in the `DeadlockDetector`. If a cycle is detected, aborts the deadlock victim; otherwise, stalls the writer in `write_dependents_of_`.
* **Read Refresh Verification (`VerifyReadRefreshSuccessful`)**:
  - Validates strictly the keys in `txn->successfully_read_keys` across the interval $(T_{\text{old}}, T_{\text{new}}]$. If no committed writes and no active uncommitted write intents were placed in this window, the refresh succeeds; otherwise, the read refresh fails and triggers a transaction abort.

---

### 3. Distributed Deadlock Detection Subsystem (`DeadlockDetector.h`, `DeadlockDetector.cpp`)
* **Wait-For Graph (WFG)**: Maintains directed dependency edges between transactions (`wait_for_graph_`).
* **Cycle Detection (`IsReachable`)**: Executes BFS from the dependency target back to the source to detect cycles upon edge insertion.
* **Victim Selection & Cleanup**: Aborts the transaction completing the cycle, removes all associated incoming/outgoing edges, and increments `deadlock_aborts_count_`.

---

### 4. Discrete Event Simulation Engine (`Simulator.h`, `Simulator.cpp`)
* **Priority Queue Event Engine**: Driven by min-heap priority queue with random priority tie-breaking for concurrent events at the same millisecond:
  - `TXN_DISPATCH`: Dispatches new transaction arrivals according to Poisson arrival rate.
  - `REQUEST_READ`: Issues global MVCC read request across all target read keys (evaluated per region).
  - `REQUEST_READ_REFRESH_READ`: Validates read refresh for reads following an uncertainty push.
  - `REQUEST_WRITE_INTENT`: Dispatches individual write intent requests per key.
  - `REQUEST_READ_REFRESH_WRITE`: Handles read refresh validation for write intent conflicts.
  - `REQUEST_COMMIT`: Makes the commit decision, transitions transaction to `STAGING`, marks client completion (`end_timestamp`), and schedules async lock resolution.
  - `ASYNC_COMMIT_RESOLVE`: Transitions transaction to `COMMITTED`, commits MVCC versions, clears write intents, and unblocks waiting transactions.
  - `TXN_ABORT`: Cleans up write intents, notifies dependents, and reschedules retry if configured.

#### Watermark Boundaries & Steady-State Concepts:
* **$T_{\text{completed\_up\_to}}$ ($T_{\text{completed}}$)**:
  - **Definition**: The latest simulation timestamp such that **all** transactions with `original_start_timestamp <= T_completed` have finished committing (`end_timestamp.has_value()`). Computed dynamically as the earliest `original_start_timestamp` among all currently in-flight/uncompleted transactions:
    $$T_{\text{completed}} = \min \left\{ \text{txn.original\_start\_timestamp} \mid \text{txn not finished} \right\}$$
  - **Usage**: Establishes the right boundary $T_{\text{end}} = T_{\text{completed}}$ of the steady-state stability window $[T_{\text{end}} - \text{stability\_interval\_ms}, T_{\text{end}}]$. Because every transaction dispatched up to $T_{\text{completed}}$ has fully terminated, metric analysis over this window is free from truncation/survivorship bias (i.e. long-running transactions are not excluded).
* **$T_{\text{resolved\_up\_to}}$ ($T_{\text{resolved}}$)**:
  - **Definition**: The latest simulation timestamp such that **all** transactions with `original_start_timestamp <= T_resolved` have had their **first attempt resolved** (either completed or aborted on attempt 1). Computed dynamically as the earliest `original_start_timestamp` among active 1st-attempt transactions:
    $$T_{\text{resolved}} = \min \left\{ \text{txn.original\_start\_timestamp} \mid \text{attempt} = 1 \land \text{txn is active} \right\}$$
  - **Usage**: Used as the evaluation watermark for **early abort rate saturation checks**. Because 1st attempts resolve much faster than retrying transactions eventually committing, $T_{\text{resolved}}$ allows detecting saturated/unviable workloads quickly without waiting for multiple retry cycles.

#### Stopping Criteria:
> **Note**: The stopping criteria and statistical analysis methodology are designed to be identical to Spanner's discrete simulation framework (`2pl_simulator`), ensuring direct, apples-to-apples comparability across database models.

1. **`CONVERGED` (Stability Window)**: Evaluated over the finalized window $[T_{\text{completed}} - \text{stability\_interval\_ms}, T_{\text{completed}}]$ (with $\text{stability\_interval\_ms} = 5000\text{ms}$, auto-adjusted to ensure at least 20 transactions per active category). Linear regression over time-bucketed metrics confirms no statistically significant upward trend in latency or abort rate.
2. **`ABORT_SATURATED` (Early Stop on Contention)**: Evaluated over the resolved window $[T_{\text{resolved}} - \text{check\_abort\_rate\_saturation\_ms}, T_{\text{resolved}}]$ (with $\text{check\_abort\_rate\_saturation\_ms} = 1000\text{ms}$). Triggers immediately if the 1st-attempt abort rate $\ge \text{saturation\_abort\_rate\_threshold}$ (`0.975`), early-terminating unviable workloads.
3. **`NOT_CONVERGED` (Timeout Cutoff)**: Terminates when simulation time reaches `max_simulation_time_cutoff_ms` ($100,000\text{ms}$) without converging or saturating.

---

### 5. Lock Utilisation Analytical Engine (`LockUtilisationCalculator.h`)
* Computes analytical per-table, per-region write lock utilisation $\rho_{t, r}$:
  $$\rho_{t, r} = \sum_{c} \lambda_c \cdot P_c(t, r) \cdot T_c$$
  where $T_c = \frac{\text{category.write\_intent\_stored} + \text{category.staging\_phase\_length}}{1000.0}\text{ seconds}$ represents the total write lock duration (including intent lock storage and asynchronous staging commit resolution).

---

### 6. Batch Evaluation & Automated Plotting (`main_eval_cockroach_batch.cpp`, `plot_workload.py`)
* **Batch Runner & Reporting**: Follows the same reporting schema and export structure as Spanner (`2pl_simulator`): iterates over JSON workload suites, sorts from easiest to hardest, applies parameter pruning on saturated workloads, and exports:
  - `latency_results.csv`, `abort_results.csv`, `throughput_results.csv`, `status_results.csv`, `stability_txns_results.csv`, `deadlock_results.csv`, and per-workload `<workload>_stats.csv`.
* **Visualization**: Generates timeline convergence plots (`<workload>_plot.png`) depicting category latencies, abort rates, and stability windows.
