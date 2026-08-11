# CockroachDB Discrete-Event Simulation Plan

This document outlines the design and event-driven architecture for the CockroachDB simulator (`cockroach_simulator/`), extending the evaluation framework alongside `sunstorm_simulator/`, `dsql_simulator/`, `2pl_simulator/`, and `singleregion_ssi_simulator/`.

---

## 1. Overview & Simulation Strategy

The CockroachDB simulator models the transactional lifecycle, Hybrid Logical Clock (HLC) timestamps, Write Intent pipelining, Read Refresh validation, and Raft consensus replication.

### Base Latency Foundation
Similarly to the Spanner and SunStorm simulators, base phase latencies (without concurrency contention) are computed using `CockroachNetworkingOnlyLatencyAndAbortEstimator`:
- **Read Phase Latency**: Includes local/remote read locality delays ($0.0 \times t_{\text{WRTT}}$ or $0.5 \times t_{\text{WRTT}}$) and local KV read processing time ($t_{\text{read}}$).
- **Compute Latency**: Business logic processing delay ($t_{\text{compute}}$).
- **Write Intent Storage Latency**: Raft consensus replication for write intents ($0.5 \times t_{\text{WRTT}}$ or $1.5 \times t_{\text{WRTT}}$ depending on SRR/MRR replication).
- **Commit Phase Latency**: Raft consensus on the `Transaction Record` ($1.0 \times t_{\text{WRTT}}$ for multi-region).

---

## 2. Transaction Lifecycle & Event Flow Graph

```mermaid
flowchart TD
    A["Event: TxnDispatched"] -->|Scheduled at t_dispatched + phase_1_latency| B["Event: RequestRead"]
    B --> C{"Active Write Intent on Read Key?"}
    
    C -- "No Intent OR Intent > T_read" --> D["Read Keys & Set T_read"]
    C -- "Uncommitted Intent < T_read" --> E["Stall in Wait-Queue / Push T_read"]
    
    E --> F{"Read Refresh Required?"}
    F -- "Keys Unmodified" --> D
    F -- "Key Overwritten" --> G["Event: TxnAbort (Read Refresh Failed)"]
    
    D --> H["Event: ComputePhaseEnd"]
    H -->|Scheduled at t_compute_end + phase_2_latency| I["Event: RequestWriteIntent"]
    
    I --> J{"WW Conflict / Lock Collision?"}
    J -- "Deadlock Detected" --> G
    J -- "No Collision / Lock Acquired" --> K["Register Write Intent in Lock Table"]
    
    K --> L["Event: RequestCommit (Transaction Record Commit)"]
    L --> M["Update TxnRecord to COMMITTED"]
    M --> N["Event: TxnCommit (Success)"]
    N --> O["Async Event: IntentResolution (Cleanup)"]
    G --> P["Schedule Txn Retry"]
```

---

## 3. Event Specifications & Physical Semantics

### 3.1 `TxnDispatched`
- **Trigger**: Client issues transaction request.
- **Actions**:
  - Assign HLC start timestamp: $T_{\text{read}} = t_{\text{now}} + \Delta t_{\text{HLC error}}$.
  - Fetch `CockroachPhaseLatencies` for transaction type from `CockroachNetworkingOnlyLatencyAndAbortEstimator`.
  - Schedule a single unified `RequestRead` event at $t_{\text{RequestRead}} = t_{\text{now}} + \text{no\_contention\_phase\_1\_ms}$ (which incorporates local/remote read locality WAN delays).

### 3.2 `RequestRead` (Unified Local & Remote Read Arrival)
- **Trigger**: Fired at leaseholder arrival time ($t_{\text{now}} = t_{\text{dispatched}} + \text{phase\_1\_latency}$).
- **Physical Semantics**:
  - Inspect `lock_table` for active uncommitted write intents on target read keys.
  - If an active write intent $B$ exists with $T_{\text{intent, B}} < T_{\text{read, A}}$:
    - Reader $A$ stalls until $B$ commits/aborts, or reader $A$ pushes its read timestamp to $T_{\text{read, A}}' = T_{\text{intent, B}} + \epsilon$.
    - Pushing $T_{\text{read, A}}$ triggers a **Read Refresh** validation.
  - Record read keys in $A$'s `read_set`.
  - Schedule `ComputePhaseEnd` at $t_{\text{ComputePhaseEnd}} = t_{\text{now}} + t_{\text{read}} + t_{\text{compute}}$.

### 3.3 `ComputePhaseEnd`
- **Trigger**: Business logic computation completes after reading keys.
- **Actions**:
  - Compute write set values.
  - Schedule unified `RequestWriteIntent` event at $t_{\text{RequestWriteIntent}} = t_{\text{now}} + \text{write\_intent\_stored\_ms}$ (which incorporates local/remote Raft consensus replication delays).

### 3.4 `RequestWriteIntent` (Unified Write Intent Arrival)
- **Trigger**: Fired at Raft range leader arrival time ($t_{\text{now}} = t_{\text{ComputePhaseEnd}} + \text{write\_intent\_stored\_ms}$).
- **Physical Semantics**:
  - Inspect `lock_table` for write-write (WW) or read-write (RW) conflicts on target write keys:
    - **WW Conflict**: If an active write intent $B$ exists, $A$ checks priority / HLC timestamp. If a cycle forms in the Wait-For Graph (WFG), trigger **Deadlock Abort**.
  - Register provisional **Write Intent** ($A \in \text{writers\_local}[key]$). Write intents act as exclusive write locks.
  - Schedule `RequestCommit` at $t_{\text{RequestCommit}} = t_{\text{now}} + \text{no\_contention\_phase\_2\_ms}$.

### 3.5 `RequestCommit`
- **Trigger**: All write intents are stored and acknowledged by Raft consensus.
- **Physical Semantics**:
  - Gateway sends commit request for the transaction's `Transaction Record` ($TxnRecord$).
  - Perform Raft consensus on $TxnRecord$ state change: `PENDING` $\rightarrow$ `COMMITTED`.
  - Once $TxnRecord$ enters `COMMITTED`, transaction $A$ is **logically committed**!
  - Record success latency and schedule `IntentResolution`.

### 3.6 `IntentResolution` (Async Background Cleanup)
- **Trigger**: Fired asynchronously after $TxnRecord$ commits.
- **Physical Semantics**:
  - Converts provisional write intents into regular MVCC values.
  - Removes intents from `lock_table` and wakes up any stalled transactions waiting in queue.

### 3.7 `TxnAbort`
- **Trigger**: Read Refresh fails OR Deadlock detected.
- **Physical Semantics**:
  - Update $TxnRecord$ to `ABORTED`.
  - Remove $A$'s write intents from `lock_table`.
  - Wake up waiting transactions.
  - Schedule transaction retry after backoff delay.

---

## 4. Concurrency Control & Verification Mechanisms

### 4.1 Write Intents as Locks
In CockroachDB, locks are not separate memory objects; they are provisional inline **Write Intents** stored alongside MVCC keys.
The simulator maintains a `LockTable`:
```cpp
struct LockData {
    std::shared_ptr<Transaction> active_intent; // Single active writer intent
    std::set<std::shared_ptr<Transaction>> active_readers;
    std::vector<std::shared_ptr<Transaction>> wait_queue;
};
```

### 4.2 Read Refresh Validation
When transaction $A$'s read timestamp is pushed from $T_{\text{read}}$ to $T_{\text{read}}'$:
1. Simulator checks MVCC write history for all keys in $A$'s `read_set` within interval $[T_{\text{read}}, T_{\text{read}}']$.
2. If **no key** was overwritten $\implies$ Read Refresh **succeeds**. $A$ updates $T_{\text{read}} \leftarrow T_{\text{read}}'$ and continues execution (incurring a small refresh latency penalty).
3. If **any key** was overwritten $\implies$ Read Refresh **fails**. $A$ triggers `TxnAbort` and retries.

### 4.3 Deadlock Detection (Wait-For Graph)
When transaction $A$ stalls waiting for write intent $B$:
1. Add edge $A \rightarrow B$ in the global `WaitForGraph`.
2. Run Depth-First Search (DFS) cycle detection.
3. If a cycle is detected (e.g. $A \rightarrow B \rightarrow A$), abort the transaction with the higher HLC timestamp / lower priority.

---

## 5. Simulator Class Structure (`cockroach_simulator/`)

```
cockroach_simulator/
├── Transaction.h              # State machine (PENDING, COMMITTED, ABORTED), HLC clock, read/write sets
├── ConcurrencyController.h   # LockTable, Write Intent tracking, Read Refresh, WFG Deadlock detector
├── Simulator.h                # Event queue scheduler & lifecycle driver
└── SimulationResult.h         # Latency distributions, throughput, and abort rate exporter
```

---

## 6. Implementation Checklist

- [ ] Create `cockroach_simulator/Transaction.h` with `TxnStatus` (`PENDING`, `COMMITTED`, `ABORTED`) and HLC timestamps.
- [ ] Create `cockroach_simulator/ConcurrencyController.h` with `LockTable`, write intent registration, Read Refresh validation, and WFG cycle detector.
- [ ] Create `cockroach_simulator/Simulator.h` with event priority queue supporting `RequestRead`, `RequestWriteIntent`, `RequestCommit`, `IntentResolution`, and `TxnAbort`.
- [ ] Add `cockroach_simulator/SimulationResult.h` with CSV exporter integration (`ExportAbortRatesCsv`).
- [ ] Add CMake build target `cockroach_simulator` in `CMakeLists.txt`.
- [ ] Add unit tests in `tests/cockroach_simulator/` verifying write intent locks, read refresh success/failure, and deadlock detection.
