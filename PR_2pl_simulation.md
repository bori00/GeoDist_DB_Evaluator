# Pull Request: Add 2PL Discrete Event Simulator Framework (`2pl_simulator`)

## Summary

This Pull Request introduces the **Two-Phase Locking (2PL) Discrete Event Simulation Framework** (`2pl_simulator`) to the repository.

`2pl_simulator` is a high-performance, modular C++ simulation and analysis engine designed to model transaction processing under Strict Two-Phase Locking (SS2PL) in distributed database architectures. It provides discrete event simulation of multi-phase transaction lifecycles, fine-grained lock contention tracking, adaptive convergence/stability analysis, statistical metric aggregation, and automated batch evaluation harness.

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

### 2. Strict Two-Phase Locking (SS2PL) Subsystem

* **[`LocksOfKey.h`](file:///home/bori/Documents/Thesis/GeoDist_DB_Evaluator/2pl_simulator/LocksOfKey.h)**: Fine-grained lock metadata structure per key, tracking active shared read lock holders, exclusive write lock holder, and blocked transaction wait queues.
* **[`LockingSystem.h`](file:///home/bori/Documents/Thesis/GeoDist_DB_Evaluator/2pl_simulator/LockingSystem.h)**: Implements SS2PL concurrency control rules:
  - Shared lock (Read) acquisition and Exclusive lock (Write) acquisition.
  - Conflict detection (Read-Write, Write-Write, Write-Read).
  - Transaction blocking and queuing when lock requests conflict.
  - Complete lock release upon commit or abort, triggering automatic cascading lock re-grants to queued transactions.

---

### 3. Discrete Event Simulation Engine (`Simulator.h`)

* **Priority Queue Event Dispatcher**: Driven by a min-heap priority queue (`EventPriorityCompare`) processing time-stamped events:
  - `TxnArrival`: Dispatches incoming transactions.
  - `NoLocksPhase1Done`: Phase 1 computation complete; triggers read lock requests.
  - `ReadPhaseDone`: Read phase complete; triggers write lock requests.
  - `WritePhaseDone`: Write phase complete; commits transaction and releases all locks.
* **Abort & Retry Model**: Aborted transactions release all acquired locks and reschedule arrival after backoff.
* **Abort-Rate Saturation Detection**: Automatically detects hyper-contention state when 1st-attempt abort rate exceeds 99% ($>0.99$) over a monitoring window, aborting early to prevent infinite simulation loops.
* **Adaptive Dynamic Stability Windowing**:
  - Dynamically computes stability window duration based on arrival rate:
    $$\text{stability\_interval\_ms} = \max\left(\frac{100.0}{\text{workload.kTxnPerSecond}} \times 1000.0,\; 5000.0\right)$$
  - Sets check frequency and abort check windows to $\frac{\text{stability\_interval\_ms}}{5.0}$.
* **Category Sampling Guarantees (`kMinTxnsPerCategoryInStabilityWindow = 5`)**:
  - `GetAdjustedTStartForMinTxnCount()`: Fast $O(N)$ window adjuster ensuring at least 5 transactions per non-zero category exist in the steady-state evaluation window $[t_{\text{start}}, t_{\text{end}}]$.
  - `HasEnoughTxnsPerCategory()`: Enforces that stability convergence (`is_converged = true`) is only declared when all non-zero categories meet the minimum transaction count threshold.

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