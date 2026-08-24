# Architectural Suggestions: Modeling Asynchronous Multi-Region Write Intent Pipelining in CockroachDB Simulator

## 1. Problem Statement
In CockroachDB, transaction write intents are dispatched in parallel from the leaseholder/gateway. Because the local region ($R_{\text{home}}$) is physically closer than remote regions ($R_{\text{remote}}$):
- Write intent requests arrive at $R_{\text{home}}$ **0.5 WRTT earlier** than at $R_{\text{remote}}$.
- Asynchronous arrival causes write intents to be acquired at different times across regions.
- Interleaved intent acquisition between concurrent multi-region transactions (e.g., Txn A writing $R_1 \rightarrow R_2$, Txn B writing $R_2 \rightarrow R_1$) creates real distributed Wait-For Graph (WFG) cycles and deadlocks.
- A regional call returning `WRITE_SUCCESS` represents only a **partial write success**. The transaction cannot commit until all write regions have successfully placed their intents.

---

## 2. Recommended Solution: Event-Driven Per-Region Pipelining

### 2.1 Per-Region Event Scheduling in Discrete-Event Simulator
Instead of scheduling a single monolithic write event, the simulator's event queue splits the write phase into **independent per-region events**:

1. **At Read Phase Completion**:
   Identify all distinct write regions $\{R_1, R_2, \dots, R_k\}$ in `txn->write_keys`.
   - Initialize `txn->total_write_regions_count = k`.
   - Initialize `txn->completed_write_regions_count = 0`.

2. **Schedule Discrete Events**:
   - **For Home Region ($R_{\text{home}}$)**:
     Schedule `Evt_RequestWriteIntent(txn, R_home)` at $t = t_{\text{now}} + \text{marked\_latency} - 0.5 \times t_{\text{WRTT}}$.
   - **For Remote Regions ($R_{\text{remote}}$)**:
     Schedule `Evt_RequestWriteIntent(txn, R_remote)` at $t = t_{\text{now}} + \text{marked\_latency}$.

---

### 2.2 Handling Partial Write Successes & Regional Stall Resolution

When `Evt_RequestWriteIntent(txn, region_id)` fires in the simulator:

```
                  +-----------------------------------+
                  | Evt_RequestWriteIntent(txn, reg)  |
                  +-----------------------------------+
                                    |
                Call ConcurrencyController::RequestWrite
                                    |
         +--------------------------+--------------------------+
         |                          |                          |
  WRITE_SUCCESS                  STALLED                    ABORTED
         |                          |                          |
Increment txn's             Wait in Concurrency         Deadlock victim!
completed_write_count       Controller stall queue       Cancel pending events
         |                          |                    Schedule TxnAbort
Is complete?                OnTxnFinalized fires
  /       \                 when blockers finalize
 Yes       No                       |
  |        |                  Re-evaluates -> WRITE_SUCCESS
Schedule   Wait for remaining       |
Commit     regional events  Increment completed_write_count
```

1. **`WRITE_SUCCESS` (Partial Success)**:
   - Increment `txn->completed_write_regions_count++`.
   - If `txn->completed_write_regions_count == total_write_regions_count`:
     - **All regions complete!** Schedule `RequestCommit` event.
   - Else:
     - Transaction remains in write phase waiting for other regional events to arrive or un-stall.

2. **`STALLED`**:
   - `RequestWrite(txn, region_id)` returns an empty vector (no event generated).
   - Transaction $T$ enters `blocked_txns_` wait queue in `ConcurrencyController` for `region_id`.
   - When blocking write intents commit/abort, `OnTxnFinalized(blocker)` automatically re-evaluates $T$ in `region_id`.
   - When re-evaluation returns `WRITE_SUCCESS`, the simulator handles it identically to a partial success: increments `completed_write_regions_count` and checks if write phase is fully finished.

3. **`ABORTED`**:
   - `DeadlockDetector` detected a WFG cycle (e.g. $T_A \rightarrow T_B \rightarrow T_A$) across regions and aborted $T$.
   - Mark `txn->status = TxnStatus::ABORTED`.
   - Cancel any pending/future regional write events for $T$.
   - Schedule `TxnAbort` event to clean up already-acquired write intents across all regions.

4. **`READ_REFRESH_NEEDED_FOR_WRITE`**:
   - Write encountered a higher committed timestamp or reader.
   - Advance `txn->commit_timestamp = new_pushed_timestamp`.
   - Schedule `RequestReadRefresh_Write` event to validate read set over $[T_{\text{read}}, T_{\text{commit}}']$.

---

## 3. Data Model Additions for `Transaction` Struct

Add explicit regional completion tracking fields to `Transaction.h`:

```cpp
struct Transaction {
    ...
    // Regional write phase completion tracking
    int total_write_regions_count{0};
    int completed_write_regions_count{0};

    bool IsWritePhaseComplete() const {
        return total_write_regions_count > 0 && 
               completed_write_regions_count == total_write_regions_count;
    }
};
```

---

## 4. Summary of Benefits
1. **Physical Accuracy**: Faithfully models physical WAN propagation delays between home vs remote regions.
2. **Natural Deadlock Emergence**: Interleaved regional write intent arrivals naturally trigger WW deadlock cycles in `DeadlockDetector`.
3. **Decoupled Architecture**: `ConcurrencyController` handles pure concurrency logic per region, while `Simulator` orchestrates discrete time events and multi-region aggregation.
