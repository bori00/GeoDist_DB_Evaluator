# Pull Request: Add 2PL Discrete Event Simulator Framework (`2pl_simulator`)

## Summary

This Pull Request introduces the **Two-Phase Locking (2PL) Discrete Event Simulation Framework** (`2pl_simulator`) to the repository.

Note that this simulation is tailored to Spanner, in that it:
* uses wound-wait in the locking system, with transactions prioritized based on their start timestamp
* requests all read-locks in parallel, and similarly all write locks in parallel.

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

* **`Database.h`, `Table.h`, `Key.h`**: Defines database topology, region partition counts, tables, and unique key representations (`table_id`, `region_id`, `key_index`).
* **`TxnTableDataAccessPattern.h`, `TxnCategory.h`**: Defines per-table key access patterns (regional vs. global sampling) and multi-phase transaction categories (weight distributions and latency specifications for computation, read phase, and write phase).
* **`Transaction.h`**: Encapsulates transaction state, arrival timestamps, acquired lock sets, attempt counts, abort flags, and completion timestamps.
* **`Workload.h`**: Loads workload specifications from JSON, models arrival Poisson process at specified transactions-per-second (TPS), samples categories according to workload proportions, and generates target read/write key sets.

---

### 2. Strict Two-Phase Locking (SS2PL) & Wound-Wait Subsystem

* **`LocksOfKey.h`**: Fine-grained lock metadata structure per key, tracking active shared read lock holders (`current_readers`), exclusive write lock holder (`current_writer`), lock state (`None`, `Read`, `Write`), and a priority-ordered wait queue (`waiting_queue`).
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

#### Behavior
* **Priority Queue Event Dispatcher**: Driven by a min-heap priority queue (`EventPriorityCompare`) processing time-stamped events:
  - `TxnArrival`: Dispatches incoming transactions sampled according to workload category proportions and target arrival rate (TPS). Each transaction starts in `no_locks_phase_1`
  - `NoLocksPhase1Done`: Phase 1 computation complete; requests all read locks in parallel across target keys. The transaction is stalled until all read locks are granted.
  - `ReadPhaseDone`: Read phase complete; requests all write locks in parallel across target keys. The transaction is stalled until all write locks are granted.
  - `WritePhaseDone`: Write phase complete; commits transaction, records stats, and releases all held locks.
* **Abort & Retry Model**: If `restart_aborted_txns` is enabled in the workload, aborted transactions immediately release all acquired locks, increment their attempt counter, and reschedule arrival.

#### Stopping Criterion
The simulation periodically evaluates execution state and terminates under one of **3 finishing statuses**:

1. **`CONVERGED` (Stability Reached)**:
   - Repeatedly checks if latencies and abort rates show a growing trend over the past `T` seconds (the "stability window" `stability_interval_ms`).
   - If no increasing trend is detected via linear regression (`is_significantly_increasing_time_aware`), the simulation reaches stability, stops early, and reports metrics based on window $[t_{\text{start}}, t_{\text{end}}]$.
   - `T` is dynamically computed and guaranteed to contain at least 5 completed transactions per non-zero category (`kMinTxnsPerCategoryInStabilityWindow = 5`).
2. **`ABORT_SATURATED` (Hyper-Contention Early Stop)**:
   - Evaluated over a window $T_{\text{sat}} = T / 5.0$.
   - Automatically stops the simulation early if the 1st-attempt transaction abort rate exceeds 99% ($>0.99$) for any transaction category, indicating severe lock saturation and preventing infinite simulation loops.
3. **`NOT_CONVERGED` (Maximum Cutoff Reached)**:
   - Triggered if simulation logical time reaches $T_{\text{max}}$ (`max_simulation_time_cutoff_ms`, set to at least $1000\,\text{s} = 1,000,000\,\text{ms}$) without achieving convergence or abort saturation.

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

#### Scope of Results: Steady-State vs. All Transactions
* **Steady-State Scope ($[t_{\text{start}}, t_{\text{end}}]$)**:
  - Applied strictly to **successfully completed transactions** within the steady-state window $[t_{\text{start}}, t_{\text{end}}]$. 
  - Computes category latency distributions ($p_{25} - p_{100}$ in `ExportLatenciesCsv`), average latencies, category completion throughputs (`ExportThroughputCsv`), and steady-state transaction counts (`ExportStabilityTxnCountsCsv`).
* **All-Transactions Scope (Full Simulation History)**:
  - Captures **all transaction attempts** dispatched throughout the entire simulation history from $t=0$ to $t_{\text{stop}}$.
  - Computes attempt-level abort probability distributions (`ExportAbortRatesCsv`, where $n$-th attempt represents transaction retries after $n-1$ prior aborts), global timeline plotting series (`ExportCsvForPlotting`), and overall attempt totals.

#### CSV Exporters
* `ExportLatenciesCsv`: Per Transaction Category latency distribution ($p_{25} - p_{100}$), based on the transactions dispatched in the stability window only
* `ExportAbortRatesCsv`: Attempt-level abort probability distributions across all transactions (nth attempt = nth transaction retry, meaning that the first n-1 attempts were aborted), based on the transactions dispatched in the stability window only
* `ExportThroughputCsv`: Expected vs actual throughput and completion rates, based on the transactions dispatched in the stability window only
* `ExportStatusCsv`: Workload classification based on the simulation end status (`CONVERGED`, `ABORT_SATURATED`, `NOT_CONVERGED`).
* `ExportStabilityTxnCountsCsv`: Per-category transaction counts in steady state (`workload,txn_index,total_txns,completed_txns`).
* `ExportCsvForPlotting`: Time-series timeline export for plotting across full simulation history (not just the stability window)

---

### 6. Batch Execution & Automation Harness (`main.cpp`, `main_eval_batch.cpp`)

* **`2pl_main` CLI (`main.cpp`)**: Command-line binary for executing a single JSON workload simulation with console reporting and plot generation.
* **`2pl_eval_batch` Driver (`main_eval_batch.cpp`)**: Automated batch evaluator for scanning workload directories:
  - Workload ordering from easiest to hardest (by TPS, MR percentage, and HOT keys).
  - Pruning heuristic (`IsEqualOrWorse`): Skips workloads guaranteed to fail (i.e. reach an 1.0 abort rate) based on prior lower-intensity failures.
  - Resumable CSV state tracking and automated output filtering, i.e. the simulation is not reran for workloads for which the results already exist in the output directory