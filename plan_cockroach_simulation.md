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
    D -->|Schedule event at t_now + delay_refresh| E["Event: RequestReadRefresh_Read"]
    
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
    O -->|Schedule event at t_now + delay_refresh| P["Event: RequestReadRefresh_Write"]
    
    P --> Q{"Read Refresh Validation over [T_read, T_commit_A']"}
    Q -- "Key Overwritten" --> G
    Q -- "Keys Unmodified" --> R["Read Refresh Succeeds -> Update T_commit_A = T_commit_A'"]
    R --> S{"Re-evaluate Write Key K at T_commit_A'"}
    S -- "Requires 2nd Read Refresh" --> G
    S -- "Uncommitted Intent D with T_intent < T_commit_A'" --> T["Stall Writer A in Wait-Queue"]
    S -- "No Conflict" --> U["Register Write Intent in Lock Table"]
    
    N -- "WW Conflict: Uncommitted Intent B with T_intent < T_commit_A" --> V{"Deadlock Cycle in WFG?"}
    V -- "Yes" --> G
    V -- "No" --> T
    T --> W["B/D Commits / Aborts -> Resume Writer A"]
    
    N -- "No Collision / Lock Acquired" --> U
    W --> U
    
    U -->|Scheduled at t_now + write_intent_stored_ms| X["Event: RequestCommit (Transaction Record Commit)"]
    X --> Y["Update TxnRecord to COMMITTED"]
    Y --> Z["Event: TxnCommit (Success)"]
    Z --> AA["Async Event: IntentResolution (Cleanup)"]
    G --> AB["Schedule Txn Retry"]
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
- **Trigger**: Fired at leaseholder arrival time ($t_{\text{now}} = t_{\text{dispatched}} + \text{no\_contention\_phase\_1\_ms}$) or upon **Stall Resolution** (when all blocking write intents finalize).
- **Physical Semantics**:
  - Inspect `key_table` and MVCC write history for target read keys $K$ in the target region:
    1. **Write $B$ (Committed Value OR Uncommitted Intent) with $T_B \in (T_{\text{read, A}}, \text{uncertainty\_window\_end\_ms\_}]$ (within Uncertainty Window)**:
       - Reader $A$ **requires a timestamp update (push)**: advances $T_{\text{read, A}}' \leftarrow T_B + \epsilon$.
       - Schedules `RequestReadRefresh_Read` event at $t_{\text{RequestReadRefresh\_Read}} = t_{\text{now}} + \text{delay}_{\text{refresh}}$.
    2. **Uncommitted Write Intent $B$ with $T_{\text{intent, B}} < T_{\text{read, A}}$ (No Timestamp Push)**:
       - Reader $A$ **gets stalled** in $B$'s wait queue until $B$ commits or aborts.
  - **Stall Resolution Re-Verification Rule**:
    - When all blocking write intents for reader $A$ finalize (commit or abort), reader $A$ **re-evaluates the complete `RequestRead` verification sequence from the beginning**.
    - This ensures reader $A$ re-verifies if any new write within its uncertainty window $(T_{\text{read, A}}, \text{uncertainty\_window\_end\_ms\_}]$ requires an Uncertainty Read Refresh before proceeding.
  - If no timestamp push and no stall occurs, compute read processing and business logic, and schedule `RequestWriteIntent` directly at:
    $$t_{\text{RequestWriteIntent}} = t_{\text{now}} + \text{read\_timestamp\_marked\_ms}$$

### 3.3 `RequestReadRefresh_Read` (Read-Phase Read Refresh Event)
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

### 3.4 `RequestWriteIntent(region)` (Per-Region Write Intent Arrival & Order Randomization — Paper §3.3.2 & §3.3.3)
- **Trigger**: Fired when write intent requests reach range leaders in a target region:
  - **Home Region Keys**: Arrives **0.5 WRTT earlier** at:
    $$t_{\text{RequestWriteIntent, Home}} = t_{\text{now}} + \text{read\_timestamp\_marked\_ms} - 0.5 \times t_{\text{WRTT}}$$
  - **Remote Region Keys**: Arrives **0.5 WRTT earlier** (after WAN transit) at:
    $$t_{\text{RequestWriteIntent, Remote}} = t_{\text{now}} + \text{read\_timestamp\_marked\_ms}$$
- **Intra-Region Key Order Randomization**:
  - Upon arrival at a region, the lock registration order for all write keys targeted **within that same region** is **randomized** (shuffled). This models realistic, non-deterministic intra-region lock acquisition order across concurrent transactions.
- **Physical Semantics**:
  For each targeted write key $K$ (processed in randomized intra-region order) at commit timestamp $T_{\text{commit, A}}$:
  1. **Read-Write (RW) Anti-Dependency Conflict (Paper §3.3.2)**:
     - If key $K$ was already read by transaction $B$ at a higher timestamp $T_{\text{read, B}} \ge T_{\text{commit, A}}$:
     - Writer $A$ **forces its commit timestamp to advance**: $T_{\text{commit, A}}' \leftarrow T_{\text{read, B}} + \epsilon$.
     - Advancing $T_{\text{commit, A}}$ **triggers a Read Refresh** on $A$'s read set over $[T_{\text{read, A}}, T_{\text{commit, A}}']$, scheduling `RequestReadRefresh_Write`.
  2. **Write-Write (WW) Conflict & Deadlock Detection (Paper §3.3.3)**:
     - **Uncommitted Intent $B$ with $T_{\text{intent, B}} < T_{\text{commit, A}}$**:
       - Add edge $A \rightarrow B$ in the global Wait-For Graph (WFG).
       - Run WFG DFS cycle detection. If a cycle forms (e.g. $A \rightarrow B \rightarrow A$), trigger **Deadlock Abort** (`TxnAbort`).
       - If no cycle forms, writer $A$ **stalls** in $B$'s wait queue until $B$ finalizes.
     - **Committed Value / Intent $B$ with $T_B > T_{\text{commit, A}}$**:
       - Writer $A$ **forces its commit timestamp to advance**: $T_{\text{commit, A}}' \leftarrow T_B + \epsilon$, triggering `RequestReadRefresh_Write`.
  3. **Write Intent Registration**:
     - Once conflicts/stalls resolve and Read Refresh succeeds, writer $A$ registers provisional **Write Intent** on key $K$.
     - Storage via Raft consensus takes **`write_intent_stored_ms`**.
     - Schedules `RequestCommit` at $t_{\text{RequestCommit}} = t_{\text{now}} + \text{write\_intent\_stored\_ms}$.

#### 3.4.1 Writer Dual Conflict Handling: Read Refresh First, Then Check Stalls
If writer $A$ during `RequestWriteIntent(region)` encounters **BOTH** a conflict requiring a Read Refresh (due to a higher-timestamp reader $B$ with $T_{\text{read, B}} \ge T_{\text{commit, A}}$ or a higher-timestamp write $C$) AND an uncommitted intent $D$ ($T_{\text{intent, D}} < T_{\text{commit, A}}$):
1. **Phase 1 (Push Timestamp & Read Refresh First)**: Writer $A$ pushes its commit timestamp $T_{\text{commit, A}}' \leftarrow \max(T_{\text{read, B}}, T_C) + \epsilon$ and dispatches `RequestReadRefresh_Write` scheduled at $t_{\text{now}} + \text{delay}_{\text{refresh}}$.
2. **Phase 2 (Evaluation at `RequestReadRefresh_Write`)**:
   - **Read Refresh Fails**: If any key in writer $A$'s read set was overwritten in $[T_{\text{read, A}}, T_{\text{commit, A}}']$, writer $A$ **immediately aborts** (`TxnAbort`). This completely avoids wasting time waiting in $D$'s stall queue!
   - **Read Refresh 1 Succeeds**: Writer $A$ updates $T_{\text{commit, A}} \leftarrow T_{\text{commit, A}}'$. Writer $A$ re-evaluates key lock states at the new commit timestamp $T_{\text{commit, A}}'$:
     - **2nd Read Refresh Limit**: If a 2nd Read Refresh would be required, writer $A$ **immediately aborts** (`TxnAbort`).
     - **Stall Check**: If uncommitted intent $D$ is still uncommitted at $T_{\text{intent, D}} < T_{\text{commit, A}}'$, check WFG cycle (abort if cycle), else enter $D$'s wait queue and **stall**.

### 3.5 `RequestReadRefresh_Write` (Write-Phase Read Refresh Event)
- **Trigger**: Fired after Read Refresh network roundtrip delay:
  $$\text{delay}_{\text{refresh}} = \begin{cases} t_{\text{read}} \approx 6.0\text{ ms} & \text{if Read is Local } (\text{IsReadLocal} = \text{true}) \\ 1.0 \times t_{\text{WRTT}} \approx 200.0\text{ ms} & \text{if Read is Remote } (\text{IsReadLocal} = \text{false}) \end{cases}$$
- **Physical Semantics**:
  - Validates all keys in writer $A$'s `read_set` against MVCC write history over $[T_{\text{read, A}}, T_{\text{commit, A}}']$.
  - **Read Refresh Fails**: If any key in `read_set` was overwritten during $[T_{\text{read, A}}, T_{\text{commit, A}}']$, trigger `TxnAbort`.
  - **Read Refresh Succeeds**: Update $T_{\text{commit, A}} \leftarrow T_{\text{commit, A}}'$. Re-evaluate write key states at $T_{\text{commit, A}}'$:
    - If a 2nd timestamp push/refresh would be required $\implies$ trigger `TxnAbort`.
    - If uncommitted write intents $D$ exist with $T_{\text{intent, D}} < T_{\text{commit, A}}' \implies$ check WFG cycle (abort if cycle), else stall writer $A$ in $D$'s wait queue.
    - Otherwise $\implies$ register write intents in `lock_table` and schedule `RequestCommit` at:
      $$t_{\text{RequestCommit}} = t_{\text{now}} + \text{write\_intent\_stored\_ms}$$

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

### 4.3 Per-Region Lock Allocation & Deadlock Victim Selection (Wait-For Graph)
By partitioning write intent requests into per-region `RequestWriteIntent(region)` events and randomizing intra-region key lock orders, transactions acquire write intent locks asynchronously across regions and keys.

When transaction $A$ encounters an active write intent held by $B$ on key $K$:
1. Add edge $A \rightarrow B$ in the global `WaitForGraph`.
2. Run Depth-First Search (DFS) cycle detection.
3. **Random Deadlock Victim Selection**: If a cycle is detected (e.g. $A \rightarrow B \rightarrow A$):
   - The simulator **randomly selects one transaction in the cycle** as the abort victim.
   - The chosen victim triggers a **Deadlock Abort** (`TxnAbort`).
4. If no cycle exists, stall transaction $A$ in $B$'s wait queue.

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

---

## 7. Model Notes

- **Read Refresh Locality Note**:
  For Read Refresh, we do not keep track of where the specific triggering key is located. Instead, the refresh latency delay is determined by transaction read locality (`IsReadLocal(txn_type)`). In practice, for local keys, the refresh is quicker ($t_{\text{read}} \approx 6.0\text{ ms}$), whereas for remote keys it is slower ($1.0 \times t_{\text{WRTT}} \approx 200.0\text{ ms}$).
