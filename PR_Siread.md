# SSI and Sunstorm: hold SIREAD locks past commit — plan

Status: implemented.

## Why

Both simulators forget a transaction's reads the moment it commits. SSI calls `SSIManager::releaseLocks` at `DurableCommitDone`, and Sunstorm calls `ConcurrencyController::releaseLocks` in `Commit`. Each removes the committed transaction from every key's readers. A later writer then only creates an rw-antidependency R → W for readers that are still `ACTIVE` or `PREPARED` (`SSIManager::writeRequest`, `ConcurrencyController::RegisterWriteAttempt`).

Serializable Snapshot Isolation (Cahill et al., and PostgreSQL's implementation) keeps SIREAD locks after commit, until every transaction that overlapped the reader has finished. The edge R → W exists whenever the two overlapped and W's write was not in R's snapshot, whether or not R has committed.

The simulators therefore miss every R → W edge where W writes after R committed but started before. Short transactions lose most of their edges. A read-only transaction in SSI reads at about 3 ms and is gone by about 12 ms. That is why read-only transactions barely raise read-write abort rates in the WithRO evaluations. Read-write readers lose edges in the same way, so read-write-only results change as well.

## Rule

W overlaps a committed reader R if W's snapshot was taken before R committed: `R.T_commit > W.T_start`. At W's write to key k, the readers that count are:

- every active (`ACTIVE` or `PREPARED`) reader of k, as today;
- every committed reader of k with `T_commit > W.T_start`.

A committed reader can be dropped once no active transaction started before it committed, i.e. `T_commit <= min(T_start)` over the active transactions. Any later transaction starts after now, which is after `T_commit`, so it would never count R either. Aborted readers are dropped immediately, as today, because an aborted transaction's reads do not matter.

## Plan

1. **`T_start` per transaction attempt.** This is when its snapshot is taken: the time of its reads, or the time they would happen for a write-only transaction.
   - **SSI:** this already exists, as `Transaction::snapshot_timestamp`, set in `readRequest`. Write-only transactions also go through `ReadLocksPhase`, with a read time of 0, so they get one too. It is renamed to `std::optional<double> t_start_ms`, read through `TStartMs()`, which throws before the snapshot is taken.
   - **Sunstorm:** snapshots are per region (`kRWSetRegionToSnapshot`, set by `ReadSnapshot`). The home region uses now, remote regions now − WRTT/2. The rule is applied per region with that region's snapshot. `Transaction::TStartMs(region)` replaces `ConcurrencyController::SnapshotOf`. The active-transaction tracking in step 3 uses the transaction's earliest snapshot over all regions, `EarliestTStartMs()`.
   - Each retry is a new attempt with a fresh snapshot.
2. **`T_commit` per transaction.** This is the time it stops being an active reader, i.e. becomes `COMMITTED`: `DurableCommitDone` in SSI, `ConcurrencyController::Commit` in Sunstorm. It is stored as `t_commit_ms`, read through `TCommitMs()`.
   - It deliberately isn't the commit decision. In SSI the decision only makes the transaction `PREPARED`, and it stays in the active readers until it is durable. Stamping the decision time would drop it for writers that started while it was still prepared.
   - Since `T_commit` is the current time, committed readers arrive in increasing `T_commit` order, so appending keeps every list sorted.
3. **Active transactions, in the simulator.** Keep a min-priority queue of active attempts, ordered by `T_start`, pushed when the snapshot is taken. This is `sim_core::ActiveTxnsByTStart` (`core/core/ActiveTxnsByTStart.h`); its `PopFinished()` runs after every event.
   - When the head has finished, pop until the head is still active. "Finished" means committed **or aborted**, since an aborted attempt is no longer active either.
   - This gives the earliest `T_start` of any active transaction; with none active, it is +∞.
4. **`LockData`:**
   1. Rename `readers` to `active_readers` and make it private (`active_readers_`). Do the same for `readers_local` in Sunstorm, which is per region. Access goes through `AddActiveReader`, `RemoveActiveReaderOnAbort` and `NumActiveReaders`.
   2. Add `committed_readers_with_siread_locks`: a `std::deque<std::pair<double, TxnPtr>>` of `(T_commit, reader)`, increasing in `T_commit`. A deque rather than a vector, because cleanup removes from the front.
   3. When a reader commits, move it from `active_readers` to the back of `committed_readers_with_siread_locks` (`MoveReaderToCommitted`). On abort, remove it from `active_readers` as today. The managers' release functions are split accordingly: `releaseLocksOnCommit` for commits, and `releaseLocks` / `releaseLocksInRegion`, used only on abort, renamed to `releaseLocksOnAbort` / `releaseLocksInRegionOnAbort`.
   4. `GetConcurrentReaders(T_start)` returns all active readers, plus the committed ones with `T_commit > T_start`. The latter are a suffix, found by binary search.
   5. `DropSireadLocksCommittedBy(t)` pops entries with `T_commit <= t` from the front.
5. **SSI `SSIManager` and Sunstorm `ConcurrencyController`:** `writeRequest` / `RegisterWriteAttempt` register rw-antidependencies from `GetConcurrentReaders(W.T_start)` instead of `readers`.
   - In Sunstorm this records both halves of the edge: `W.in_RW_conflicts[r]` and `R.out_RW_conflicts[r]`.
   - The commit-time dangerous-structure check is unchanged. It already counts a committed `a` in a → b → c, since it skips only `ABORTED`.
6. **Cleanup.** After every pop from the active-transaction queue (N = 1), the simulator calls the manager's `CleanupSireadLocks(t)`, which drops every SIREAD lock with `T_commit <= t`.
   - The threshold also has to cover transactions that haven't taken their snapshot yet. In SSI, `t = min(min_active_T_start, now)`, since those transactions will snapshot at or after now. In Sunstorm, `t = min(min_active_T_start, now − WRTT/2)`, because a transaction arriving later can still back-date a remote snapshot by WRTT/2.
   - Scanning every key would be too slow: `lock_table` is pre-populated with every key of the database. Instead the manager keeps a global FIFO of every committed transaction, readers or not, in commit order.
   - Cleanup pops that FIFO while `T_commit <= t`, and for each popped transaction trims the front of each of its read keys' `committed_readers_with_siread_locks`. Commits are in time order, so those entries are at the front.
   - The cost is proportional to what is dropped, so N can be small, even 1.

## Things to check while implementing

- **Sunstorm's conflict graph owns its edges through `shared_ptr` sets in both directions.** Edges to retained committed readers must not keep transactions alive forever (`UnlinkFromConflictGraph` exists because of one such leak).
  - Committed transactions in fact never released their edges, even before this change: only aborts unlinked.
  - Unlinking from peers when the SIREAD locks are dropped would change outcomes. A peer that is still the pivot b of an active transaction's check reads its `in_RW_conflicts`, and a dropped transaction can be an `a` there.
  - Done: cleanup clears the popped transaction's own `out_RW_conflicts`. That is safe because X's out-set is read only in two places, and neither can happen once X has committed:
    - `VerifyNoDangerousStructures` reads `txn->out_RW_conflicts` only for the validating `txn` itself. Pivots are checked through `b->in_RW_conflicts`, and `a` and `d` only through their status. A committed X is never validated again.
    - `UnlinkFromConflictGraph(X)` reads it when X aborts, and a committed X never does. When a peer aborts, `UnlinkFromConflictGraph(peer)` only erases the peer from X's out-set, which is a no-op once cleared.

    Peers keep their own edges to X, so X still counts as `a` or `d` exactly as before. This breaks the R.out ∋ W / W.in ∋ R cycles. Cycles made of in-sets alone (W.in ∋ R and R.in ∋ W) can remain.
  - Possible further fix for the in-sets, deferred for a later review: cleanup also clears the popped transaction's own `in_RW_conflicts`. That set is read only while the transaction can be the pivot b of an active transaction's check, which needs it to overlap that transaction, and that is impossible once popped. This would break the remaining cycles without changing any outcome, and gave byte-identical results in a trial.
  - SSI keeps only `in_RW_conflicts` and already clears it at commit.
- **Memory at high TPS:** retained readers grow with TPS × the longest active transaction's lifetime. Long multi-region Sunstorm transactions and retry storms widen that window.
- **Determinism:** the new structures are ordered by time. Where several readers share a `T_commit`, iterate them in a fixed order, e.g. attempt order (`AttemptLess`), not pointer order.

## No gap on the read side

R → W also exists when W writes x first and R reads x later without seeing W's write, i.e. W committed after R's snapshot. While W is active or prepared, `readRequest` / `RegisterReadAttempt` already record the edge. A W that has already committed when R reads is skipped there, but that case needs no edge:

- **SSI:** the snapshot is taken at the read itself (`readRequest`). A writer already `COMMITTED` then committed before the snapshot, so R sees its write. A writer that has decided but is not yet durable is `PREPARED`, so it is handled as active.
- **Sunstorm, home region:** the same holds, since `RequestRead_Local` takes the snapshot and registers the reads at the same instant.
- **Sunstorm, remote regions:** the snapshot is back-dated by WRTT/2, and the reads are registered only at `RequestCommit_RemoteRegion`. A writer that commits in between bumps `last_write_timestamp` past the snapshot, and `VerifyValidAsyncSnapshotPerRegion` aborts R outright. That is stricter than recording the edge.

## Out of scope

- **PostgreSQL's read-only optimizations** (safe snapshots, and the rule that a read-only T_in only matters if T_out committed before its snapshot). Both would reduce aborts. Leaving them out keeps the model conservative.

## Verification

- **Results change by design:** every SSI and Sunstorm result changes, read-write-only included, so all of them need re-running.
- **Before the full re-run:**
  - Check on a few low-contention workloads that edges are now created for writers that overlapped an already-committed reader.
  - Check that SIREAD lock counts stay bounded over a long run.
  - Check that read-write abort rates rise monotonically with the read-only percentage in the WithRO sets.
