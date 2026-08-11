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
    B --> C{"Inspect Read Key K in Lock/MVCC Table"}
    
    C -- "Uncommitted Intent B with T_intent < T_read" --> D["Stall Reader A in Wait-Queue"]
    D --> E["B Commits / Aborts -> Resume A"]
    
    C -- "Write B (Committed or Intent) with T_B > T_read in Uncertainty Window" --> F["Update Timestamp: Push T_read to T_B + eps"]
    F -->|Schedule event at t_now + delay_refresh| G["Event: RequestReadRefresh"]
    
    G --> H{"Read Refresh Validation over [T_read, T_read']"}
    H -- "Keys Unmodified" --> I["Read Refresh Succeeds -> Continue at T_read'"]
    H -- "Key Overwritten" --> J["Event: TxnAbort (Read Refresh Failed)"]
    
    C -- "No Conflict" --> I
    E --> I
    
    I --> K["Event: ComputePhaseEnd"]
    K -->|Scheduled at t_compute_end + phase_2_latency| L["Event: RequestWriteIntent"]
    
    L --> M{"WW Conflict / Lock Collision?"}
    M -- "Deadlock Detected" --> J
    M -- "No Collision / Lock Acquired" --> N["Register Write Intent in Lock Table"]
    
    N --> O["Event: RequestCommit (Transaction Record Commit)"]
    O --> P["Update TxnRecord to COMMITTED"]
    P --> Q["Event: TxnCommit (Success)"]
    Q --> R["Async Event: IntentResolution (Cleanup)"]
    J --> S["Schedule Txn Retry"]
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
  - Inspect `lock_table` and MVCC write history for target read keys $K$:
    1. **Uncommitted Write Intent $B$ with $T_{\text{intent, B}} < T_{\text{read, A}}$**:
       - Transaction $B$ is uncommitted with a lower timestamp.
       - Reader $A$ **gets stalled** in $B$'s wait queue until $B$ commits or aborts.
    2. **Write $B$ (Committed Value OR Uncommitted Intent) with $T_B > T_{\text{read, A}}$ (within Uncertainty Window)**:
       - Transaction $B$ wrote a committed value OR created an uncommitted write intent at a higher timestamp $T_B > T_{\text{read, A}}$ within $A$'s clock uncertainty window $[T_{\text{read, A}}, T_{\text{read, A}} + \text{MaxOffset}]$.
       - Reader $A$ **requires a timestamp update (push)**: advances $T_{\text{read, A}}' \leftarrow T_B + \epsilon$.
       - Schedules a dedicated `RequestReadRefresh` event at:
         $$t_{\text{RequestReadRefresh}} = t_{\text{now}} + \text{delay}_{\text{refresh}}$$
         where $\text{delay}_{\text{refresh}}$ depends on read locality (see Section 3.3).
  - Record read keys in $A$'s `read_set`.
  - If no timestamp push occurs, schedule `ComputePhaseEnd` at $t_{\text{ComputePhaseEnd}} = t_{\text{now}} + t_{\text{read}} + t_{\text{compute}}$.

### 3.3 `RequestReadRefresh` (Dedicated Read Refresh Event)
- **Trigger**: Fired after Read Refresh network roundtrip delay:
  $$\text{delay}_{\text{refresh}} = \begin{cases} t_{\text{read}} \approx 6.0\text{ ms} & \text{if Read is Local } (\text{IsReadLocal} = \text{true}) \\ 1.0 \times t_{\text{WRTT}} \approx 200.0\text{ ms} & \text{if Read is Remote } (\text{IsReadLocal} = \text{false}) \end{cases}$$
- **Physical Semantics**:
  - Validates all keys in $A$'s `read_set` against MVCC write history over $[T_{\text{read, A}}, T_{\text{read, A}}']$.
  - **Read Refresh Fails**: If any key in `read_set` was overwritten during $[T_{\text{read, A}}, T_{\text{read, A}}']$, trigger `TxnAbort`.
  - **Read Refresh Succeeds**: If no read key was overwritten, update $T_{\text{read, A}} \leftarrow T_{\text{read, A}}'$ and proceed to `ComputePhaseEnd` at $t_{\text{ComputePhaseEnd}} = t_{\text{now}} + t_{\text{compute}}$.

### 3.4 `ComputePhaseEnd`
- **Trigger**: Business logic computation completes after reading keys.
- **Actions**:
  - Compute write set values.
  - Schedule unified `RequestWriteIntent` event at $t_{\text{RequestWriteIntent}} = t_{\text{now}} + \text{write\_intent\_stored\_ms}$ (which incorporates local/remote Raft consensus replication delays).

### 3.5 `RequestWriteIntent` (Unified Write Intent Arrival)
- **Trigger**: Fired at Raft range leader arrival time ($t_{\text{now}} = t_{\text{ComputePhaseEnd}} + \text{write\_intent\_stored\_ms}$).
- **Physical Semantics**:
  - Inspect `lock_table` for write-write (WW) or read-write (RW) conflicts on target write keys:
    - **WW Conflict**: If an active write intent $B$ exists, $A$ checks priority / HLC timestamp. If a cycle forms in the Wait-For Graph (WFG), trigger **Deadlock Abort**.
  - Register provisional **Write Intent** ($A \in \text{writers\_local}[key]$). Write intents act as exclusive write locks.
  - Schedule `RequestCommit` at $t_{\text{RequestCommit}} = t_{\text{now}} + \text{no\_contention\_phase\_2\_ms}$.

### 3.6 `RequestCommit`
- **Trigger**: All write intents are stored and acknowledged by Raft consensus.
- **Physical Semantics**:
  - Gateway sends commit request for the transaction's `Transaction Record` ($TxnRecord$).
  - Perform Raft consensus on $TxnRecord$ state change: `PENDING` $\rightarrow$ `COMMITTED`.
  - Once $TxnRecord$ enters `COMMITTED`, transaction $A$ is **logically committed**!
  - Record success latency and schedule `IntentResolution`.

### 3.7 `IntentResolution` (Async Background Cleanup)
- **Trigger**: Fired asynchronously after $TxnRecord$ commits.
- **Physical Semantics**:
  - Converts provisional write intents into regular MVCC values.
  - Removes intents from `lock_table` and wakes up any stalled transactions waiting in queue.

### 3.8 `TxnAbort`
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

### 4.2 Read Refresh Validation & Timestamp Pushing
When transaction $A$'s read timestamp is pushed from $T_{\text{read}}$ to $T_{\text{read}}'$ (due to encountering any write $B$ — committed value or uncommitted write intent — with $T_B > T_{\text{read, A}}$ within $A$'s uncertainty window):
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
