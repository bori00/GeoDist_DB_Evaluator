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
    
    C -- "Write B (Committed or Intent) with T_B > T_read in Uncertainty Window" --> D["Update Timestamp: Push T_read to T_B + eps"]
    D -->|Schedule event at t_now + delay_refresh| E["Event: RequestReadRefresh"]
    
    E --> F{"Read Refresh Validation over [T_read, T_read']"}
    F -- "Key Overwritten" --> G["Event: TxnAbort (Read Refresh Failed)"]
    F -- "Keys Unmodified" --> H["Read Refresh 1 Succeeds -> Update T_read = T_read'"]
    
    H --> I{"Re-evaluate Key K at T_read'"}
    I -- "Requires 2nd Read Refresh (T_D > T_read')" --> G
    I -- "Uncommitted Intent B with T_intent < T_read'" --> J["Stall Reader A in Wait-Queue"]
    I -- "No Conflict" --> K["Schedule RequestWriteIntent"]
    
    C -- "Uncommitted Intent B with T_intent < T_read (No Timestamp Push)" --> J
    C -- "No Conflict" --> K
    
    J --> L["B Commits / Aborts -> Resume A"]
    L --> K
    
    K -->|Scheduled at t_now + read_timestamp_marked_ms| M["Event: RequestWriteIntent"]
    
    M --> N{"Inspect Write Key K in Lock/MVCC Table"}
    N -- "RW Conflict: Reader B has T_read_B > T_commit_A" --> O["Push Commit Timestamp T_commit_A to T_read_B + eps"]
    N -- "WW Conflict: Committed Write B has T_B > T_commit_A" --> O
    O -->|Schedule event at t_now + delay_refresh| E
    
    N -- "WW Conflict: Uncommitted Intent B with T_intent < T_commit_A" --> P{"Deadlock Cycle in WFG?"}
    P -- "Yes" --> G
    P -- "No" --> Q["Stall Writer A in Wait-Queue"]
    Q --> R["B Commits / Aborts -> Resume Writer A"]
    
    N -- "No Collision / Lock Acquired" --> S["Register Write Intent in Lock Table"]
    R --> S
    
    S -->|Scheduled at t_now + write_intent_stored_ms| T["Event: RequestCommit (Transaction Record Commit)"]
    T --> U["Update TxnRecord to COMMITTED"]
    U --> V["Event: TxnCommit (Success)"]
    V --> W["Async Event: IntentResolution (Cleanup)"]
    G --> X["Schedule Txn Retry"]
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
- **Trigger**: Fired at leaseholder arrival time ($t_{\text{now}} = t_{\text{dispatched}} + \text{no\_contention\_phase\_1\_ms}$).
- **Physical Semantics**:
  - Inspect `lock_table` and MVCC write history for target read keys $K$:
    1. **Write $B$ (Committed Value OR Uncommitted Intent) with $T_B > T_{\text{read, A}}$ (within Uncertainty Window)**:
       - Transaction $B$ wrote a committed value OR created an uncommitted write intent at a higher timestamp $T_B > T_{\text{read, A}}$ within $A$'s clock uncertainty window $[T_{\text{read, A}}, T_{\text{read, A}} + \text{MaxOffset}]$.
       - Reader $A$ **requires a timestamp update (push)**: advances $T_{\text{read, A}}' \leftarrow T_B + \epsilon$.
       - Schedules a dedicated `RequestReadRefresh` event at $t_{\text{RequestReadRefresh}} = t_{\text{now}} + \text{delay}_{\text{refresh}}$ (see Section 3.3).
    2. **Uncommitted Write Intent $B$ with $T_{\text{intent, B}} < T_{\text{read, A}}$ (No Timestamp Push)**:
       - Transaction $B$ is uncommitted with a lower timestamp.
       - If no higher-timestamp push occurred, reader $A$ **gets stalled** in $B$'s wait queue until $B$ commits or aborts.
  - Record read keys in $A$'s `read_set`.
  - If no timestamp push and no stall occurs, compute read processing and business logic, and schedule `RequestWriteIntent` directly at:
    $$t_{\text{RequestWriteIntent}} = t_{\text{now}} + \text{read\_timestamp\_marked\_ms}$$

#### 3.2.1 Dual Conflict Handling & Post-Refresh Loop Limit
If reader $A$ encounters **BOTH** an uncommitted intent $B$ ($T_{\text{intent, B}} < T_{\text{read, A}}$) AND a higher-timestamp write $C$ ($T_C > T_{\text{read, A}}$ in uncertainty window):
1. **Phase 1 (Push & Read Refresh First)**: Reader $A$ pushes its timestamp $T_{\text{read, A}}' \leftarrow T_C + \epsilon$ and dispatches `RequestReadRefresh` scheduled at $t_{\text{now}} + \text{delay}_{\text{refresh}}$.
2. **Phase 2 (Evaluation at `RequestReadRefresh`)**:
   - **Read Refresh Fails**: If any key in $A$'s read set was overwritten in $[T_{\text{read, A}}, T_{\text{read, A}}']$, $A$ **immediately aborts** (`TxnAbort`). This completely avoids wasting time in $B$'s stall queue!
   - **Read Refresh 1 Succeeds**: If no read key was overwritten, $A$ updates $T_{\text{read, A}} \leftarrow T_{\text{read, A}}'$ and re-evaluates key states at $T_{\text{read, A}}'$:
     - **2nd Read Refresh Limit**: If another write $D$ is encountered at $T_D > T_{\text{read, A}}'$ requiring a 2nd Read Refresh, transaction $A$ **immediately aborts** (`TxnAbort`).
     - **Stall Check**: If an uncommitted intent $B$ is still uncommitted at $T_{\text{intent, B}} < T_{\text{read, A}}'$, $A$ enters $B$'s wait queue and **stalls**.

### 3.3 `RequestReadRefresh` (Dedicated Read Refresh Event)
- **Trigger**: Fired after Read Refresh network roundtrip delay:
  $$\text{delay}_{\text{refresh}} = \begin{cases} t_{\text{read}} \approx 6.0\text{ ms} & \text{if Read is Local } (\text{IsReadLocal} = \text{true}) \\ 1.0 \times t_{\text{WRTT}} \approx 200.0\text{ ms} & \text{if Read is Remote } (\text{IsReadLocal} = \text{false}) \end{cases}$$
- **Physical Semantics**:
  - Validates all keys in $A$'s `read_set` against MVCC write history over $[T_{\text{read, A}}, T_{\text{read, A}}']$.
  - **Read Refresh Fails**: If any key in `read_set` was overwritten during $[T_{\text{read, A}}, T_{\text{read, A}}']$, trigger `TxnAbort`.
  - **Read Refresh Succeeds**: Update $T_{\text{read, A}} \leftarrow T_{\text{read, A}}'$. Re-evaluate read key states:
    - If a 2nd timestamp push/refresh would be required $\implies$ trigger `TxnAbort`.
    - If uncommitted write intents $B$ exist with $T_{\text{intent, B}} < T_{\text{read, A}}' \implies$ stall $A$ in $B$'s wait queue.
    - Otherwise $\implies$ schedule `RequestWriteIntent` directly at:
      $$t_{\text{RequestWriteIntent}} = t_{\text{now}} + \text{read\_timestamp\_marked\_ms}$$

### 3.4 `RequestWriteIntent` (Unified Write Intent Arrival — Paper §3.3.2 & §3.3.3)
- **Trigger**: Fired at Raft range leader arrival time ($t_{\text{now}} = t_{\text{RequestRead/Refresh}} + \text{read\_timestamp\_marked\_ms}$).
- **Physical Semantics**:
  When writer $A$ attempts to write key $K$ at commit timestamp $T_{\text{commit, A}}$:
  1. **Read-Write (RW) Conflict (Paper §3.3.2)**:
     - If key $K$ was already read by transaction $B$ at a higher timestamp $T_{\text{read, B}} \ge T_{\text{commit, A}}$:
     - Writer $A$ **forces its commit timestamp to advance**: $T_{\text{commit, A}}' \leftarrow T_{\text{read, B}} + \epsilon$.
     - Advancing $T_{\text{commit, A}}$ **triggers a Read Refresh** on $A$'s read set over $[T_{\text{read, A}}, T_{\text{commit, A}}']$, scheduling `RequestReadRefresh`.
  2. **Write-Write (WW) Conflict (Paper §3.3.3)**:
     - **Uncommitted Intent $B$ with $T_{\text{intent, B}} < T_{\text{commit, A}}$**: Writer $A$ **stalls** in $B$'s wait queue until $B$ finalizes. Global WFG deadlock detector checks for cycle formation (triggers `TxnAbort` if cycle detected).
     - **Committed Value / Intent $B$ with $T_B > T_{\text{commit, A}}$**: Writer $A$ **forces its commit timestamp to advance**: $T_{\text{commit, A}}' \leftarrow T_B + \epsilon$, triggering a Read Refresh on $A$'s read set.
  3. **Write Intent Registration**:
     - Once conflicts/stalls resolve and Read Refresh succeeds, writer $A$ registers provisional **Write Intent** on key $K$.
     - Storage via Raft consensus takes **`write_intent_stored_ms`**.
     - Schedules `RequestCommit` at $t_{\text{RequestCommit}} = t_{\text{now}} + \text{write\_intent\_stored\_ms}$.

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
