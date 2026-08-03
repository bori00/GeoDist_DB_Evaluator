# Pull Request: Add 2PL Discrete Event Simulator Framework (`2pl_simulator`)

## Summary

This Pull Request introduces the **Two-Phase Locking (2PL) Discrete Event Simulation Framework** (`2pl_simulator`) to the repository.
---

## Architectural Overview

The framework is structured into five core sub-systems:

```
                      +------------------------------------------+
                      |         JSON Workload Loader             |
                      |              (Workload.h)                |
                      +--------------------+---------------------+
                                           |
                                           v
+------------------------+    +------------+------------+    +-----------------------+
|  Lock Utilization      |    | Discrete Event Engine   |    | Strict 2PL Locking    |
|  Analytical Calculator |    |      (Simulator.h)      |    | Subsystem             |
| (LockUtilisationCalc)  |    +------------+------------+    |  (LockingSystem.h)    |
+------------------------+                 |                 +-----------------------+
                                           v
                      +--------------------+---------------------+
                      |      Statistical Analysis & CSV      |
                      |     (SimulationResult.h / main)      |
                      +------------------------------------------+
```

---

## Core Framework Components

### 1. Domain Data Models & Workload Processing

* **[`Database.h`](file:///home/bori/Documents/Thesis/GeoDist_DB_Evaluator/2pl_simulator/Database.h), [`Table.h`](file:///home/bori/Documents/Thesis/GeoDist_DB_Evaluator/2pl_simulator/Table.h), [`Key.h`](file:///home/bori/Documents/Thesis/GeoDist_DB_Evaluator/2pl_simulator/Key.h)**: Defines database topology, region partition counts, tables, and unique key representations (`table_id`, `region_id`, `key_index`).
* **[`TxnTableDataAccessPattern.h`](file:///home/bori/Documents/Thesis/GeoDist_DB_Evaluator/2pl_simulator/TxnTableDataAccessPattern.h), [`TxnCategory.h`](file:///home/bori/Documents/Thesis/GeoDist_DB_Evaluator/2pl_simulator/TxnCategory.h)**: Defines per-table key access patterns (regional vs. global sampling) and multi-phase transaction categories (weight distributions and latency specifications for computation, read phase, and write phase).
* **[`Transaction.h`](file:///home/bori/Documents/Thesis/GeoDist_DB_Evaluator/2pl_simulator/Transaction.h)**: Encapsulates transaction state, arrival timestamps, acquired lock sets, attempt counts, abort flags, and completion timestamps.
* **[`Workload.h`](file:///home/bori/Documents/Thesis/GeoDist_DB_Evaluator/2pl_simulator/Workload.h)**: Loads workload specifications from JSON, models arrival Poisson process at specified transactions-per-second (TPS), samples categories according to workload proportions, and generates target read/write key sets.

---

### 2. Strict Two-Phase Locking (SS2PL) & Wound-Wait Subsystem

* **[`LocksOfKey.h`](file:///home/bori/Documents/Thesis/GeoDist_DB_Evaluator/2pl_simulator/LocksOfKey.h)**: Fine-grained lock metadata structure per key, tracking active shared read lock holders (`current_readers`), exclusive write lock holder (`current_writer`), lock state (`None`, `Read`, `Write`), and a priority-ordered wait queue (`waiting_queue`).
* **Transaction Priority Model**:
  - Transaction priority is determined strictly by age based on initial dispatch timestamp (`start_timestamp`).
  - **Older transactions (smaller `start_timestamp`) have higher priority over younger transactions (larger `start_timestamp`)**
  - Deterministic tie-breaking is enforced via `txn_id` (`a->txn_id < b->txn_id`).
* **Priority-Ordered Wait Queues (`LockRequestPriorityCompare`)**:
  - `waiting_queue` is implemented as a min-heap priority queue sorted primarily by `start_timestamp` ascending.
  - Ensures the highest-priority (oldest) waiting transaction always occupies the head of the queue (`waiting_queue.top()`), preventing starvation.
* **Wound-Wait Deadlock Prevention Protocol (`RequestLock`)**:
  - Non-blocking, preemptive deadlock prevention algorithm implemented in `RequestLock(txn, key, is_write)`:
  - When a requesting transaction $T_{\text{req}}$ encounters a lock conflict with active lock holder(s) $T_{\text{holder}}$:
    - **If $T_{\text{req}}$ is older than $T_{\text{holder}}$**: $T_{\text{req}}$ **wounds** $T_{\text{holder}}$. $T_{\text{holder}}$ is immediately marked aborted (`is_aborted = true`), its held read/write locks across all database keys are released via `ReleaseLocksInternal`, and $T_{\text{holder}}$ is scheduled for retry.
    - **If $T_{\text{req}}$ is younger than $T_{\text{holder}}$**: $T_{\text{req}}$ **waits** by pushing its lock request into the key's priority `waiting_queue`.
* **Cascading Lock Grant Mechanism (`GrantLocksIfPossible`)**:
  - Upon lock release or transaction abort cleanup, `GrantLocksIfPossible()` inspects updated keys:
  - **Write Lock Grant**: Granted to the top waiting transaction if state is `LockState::None` and top request is `Write`.
  - **Read Lock Grant**: Granted concurrently to all contiguous waiting `Read` requests at the head of the queue if state is `LockState::None` or `LockState::Read`.

---

### 3. Discrete Event Simulation Engine (`Simulator.h`)

* **Priority Queue Event Dispatcher**: Driven by a min-heap priority queue (`EventPriorityCompare`) processing time-stamped events:
  - `TxnArrival`: Dispatches incoming transactions.
  - `NoLocksPhase1Done`: Phase 1 computation complete; triggers read lock requests.
  - `ReadPhaseDone`: Read phase complete; triggers write lock requests.
  - `WritePhaseDone`: Write phase complete; commits transaction and releases all locks.
* **Abort & Retry Model**: (if the flag is set in the workload) Aborted transactions release all acquired locks and reschedule arrival after backoff.
* **Abort-Rate Saturation Detection**: Automatically detects hyper-contention state when 1st-attempt abort rate exceeds 99% ($>0.99$) over a monitoring window, aborting early to prevent infinite simulation loops.
* **Adaptive Dynamic Stability Windowing**:
  - Repeatedly checks if the latencies and the abort rates show a growing trend over the past `T` seconds - the "stability window"
    - If no, the simulation is decided to have reached stability. The simulation is stopped and the results are reported based on this stability window
    - Else, the simulation continues.
    - `T` is set such that it contains at the very least 5 transactions per transaction category
    - There is a threshold `T_max`: if the simulation reaches logical time `T_max` and still no convergence and no abort rate saturation is achieved, then the simulation is stopped with a `NOT_CONVERGED` status
  - The stability window contains only transactions which have successfully completed, i.e. no aborted or in-flight transactions

---

### 4. Lock Utilization Analytical Engine (`LockUtilisationCalculator.h`)

* **Analytical Metric Estimator**: Based on the 
  * transaction rates per transaction category `R_i`
  * the probability that each transaction of type `i` accesses key `K`: `P_ik`
  * the lock holding times per transaction, for write locks `K` only: `W_ik`
calculates the lock utilisation ratio (based on queueing theory) for a given lock (key) (note: only write requests are considered, as read locks are not exclusive). This marks: in what percentage of time is a lock expected to be held by a transaction.

In general, we expect that workloads with any key with a utilisation ratio > 1 is unfeasible (i.e. will result in latencies growing to infinity).


---

### 5. Statistical Analysis & Export Primitives (`SimulationResult.h`)

* **Metric Aggregation & Percentiles**: Calculates overall and per-category completion throughput, average latencies, and percentiles ($p_{25}, p_{50}, p_{75}, p_{90}, p_{99}, p_{100}$).
* **Linear Regression Trend Analysis**: Uses time-aware linear regression (`is_significantly_increasing_time_aware`) over time buckets to detect statistically significant increasing trends in latency or abort rates.
* **CSV Export Capabilities**:
  - `ExportLatenciesCsv`: Per Transaction Category latency distribution ($p_{25} - p_{100}$).
  - `ExportAbortRatesCsv`: Attempt-level abort probability distributions (nth attempt = nth transaction retry, meaning that the first n-1 attempts were aborted)
  - `ExportThroughputCsv`: Expected vs actual throughput and completion rates.
  - `ExportStatusCsv`: Workload classification (`CONVERGED`, `ABORT_SATURATED`, `NOT_CONVERGED`).
  - `ExportStabilityTxnCountsCsv`: Per-category transaction counts in steady state (`workload,txn_index,total_txns,completed_txns`).
  - `ExportCsvForPlotting`: Time-series timeline export for plotting.

---

### 6. Batch Execution & Automation Harness (`main.cpp`, `main_eval_batch.cpp`)

* **`2pl_main` CLI (`main.cpp`)**: Command-line binary for executing a single JSON workload simulation with console reporting and plot generation.
* **`2pl_eval_batch` Driver (`main_eval_batch.cpp`)**: Automated batch evaluator for scanning workload directories:
  - Workload ordering from easiest to hardest (by TPS, MR percentage, and HOT keys).
  - Pruning heuristic (`IsEqualOrWorse`): Skips workloads guaranteed to fail (i.e. reach an 1.0 abort rate) based on prior lower-intensity failures.
  - Resumable CSV state tracking and automated output filtering, i.e. the simulation is not reran for workloads for which the results already exist in the output directory