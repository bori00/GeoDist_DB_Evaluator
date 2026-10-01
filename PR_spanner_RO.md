# Spanner (2PL): read-only transactions — plan

Status: plan only, nothing implemented yet. Write-only transactions are out of scope.

## Why

The 2PL simulator treats a read-only (RO) transaction like a read-write one with an empty write set: it takes read locks, then waits out the read-write phase and the commit wait before releasing them. Spanner does neither. An RO transaction gets a read timestamp `s_read` and then performs lock-free snapshot reads at `s_read`. It never blocks writers and never commits. What it can do is wait, if a replica is not yet up to date at `s_read` (spanner.pdf §4.1.3, §4.1.4).

## Background (spanner.pdf)

- A replica can serve a read at `t` if `t ≤ t_safe`, where `t_safe = min(t_Paxos_safe, t_TM_safe)` (§4.1.3).
- `t_TM_safe` is `min(s_prepare) − 1` over transactions prepared but not yet committed; it is ∞ if there are none. §4.2.4 refines this to a fine-grained, per-key-range mapping, so a read is only checked against prepared transactions on the keys it touches.
- In its basic form, `t_Paxos_safe` is the timestamp of the highest applied Paxos write. §4.2.4 adds `MinNextTS`: the leader promises a lower bound for its next write timestamp, so `t_Paxos_safe` can advance without writes. By default the leader advances it every 8 s, or on demand from followers.
- An RO transaction that spans several groups reads at `s_read = TT.now().latest` and may wait for `t_safe` to catch up (§4.2.2).

## Design

The simulator doesn't know about shards. Safe time is therefore tracked per key, following §4.2.4's fine-grained refinement, and each key is led from its home region.

We assume every RO transaction is multi-shard, i.e. it spans several Paxos groups, even when all its keys are in one region. That is the case §4.2.2 handles with `s_read = TT.now().latest` and no negotiation round, so we never use the `LastTS()`-based timestamp for single-group reads.

### Clock

- All timestamps come from `sim_core::SyncedClock`, the clock DSQL uses. It needs a sawtooth clock error and a sawtooth clock uncertainty. DSQL's `MakeClock` moves to `sim_core` so both simulators share it.
- The clock is built only when the workload has RO categories. Existing Spanner environments, which use distribution or Ornstein–Uhlenbeck errors, and all read-write results therefore stay valid.
- Commit wait is unchanged: `max(0, 2ε − min_time_since_t_latest_ms)`.

### Prepare and commit timestamps

- A transaction counts as prepared once it holds all its write locks. That's the moment `IsPrepared()` becomes true, the same one the no-wound-after-prepare rule uses.
- At that moment, for each key it writes: `s_prepare(key) = clock.At(key.region, t).Latest()`, using the clock of the key's home region.
- The transaction's commit timestamp is `s_commit = max over its write keys of s_prepare(key)`. Spanner also requires `s_commit ≥ TT.now().latest` at the coordinator's decision. We drop that for simplicity, which makes `s_commit` slightly low. On the follower path (below) that errs conservatively.
- Each key keeps a list of pending prepared writes. An entry is added at prepare and removed at `WritePhaseDone` (apply and release), or when the transaction aborts. Removal on abort matters when `allow_wound_after_prepare` is true.
- `t_min_prepared(key)` = the minimum `s_prepare` over the key's pending entries, or ∞ if there are none.

### Read timestamp

`s_read = clock.At(home_region, t_db_arrival).Latest()`, i.e. `TT.now().latest` from the transaction's home region, taken as soon as the transaction reaches the database. `t_db_arrival` is the transaction's arrival time, or arrival + 0.5 WRTT if it is sent remotely (`is_sent_remotely`), matching the remote client delay the simulator already applies. Every RO transaction uses it, since we treat all of them as multi-shard.

### Reading a key: leader and follower

RO transactions take no locks. The `LockingSystem` keeps track of every RO transaction in flight: its `s_read`, the keys it still has to read, and whether any key was read at a remote leader.

**Leader read.** It is served at the key's leader, in the key's home region.
- `min_next_ts(region)` = the running maximum of `clock.At(region, now).Earliest()`, sampled every `x` ms (see the implementation plan). TrueTime guarantees that no later write gets a timestamp below it: `latest(t₁) ≥ t₁ ≥ t₀ ≥ earliest(t₀)`. That holds across clock syncs too, because `SyncedClock` enforces |error| ≤ ε.
- `t_safe(key) = min(t_min_prepared(key), min_next_ts(key.region))`.
- The read is served once `s_read < t_min_prepared(key)` and `s_read ≤ min_next_ts(key.region)`. Equality with `t_min_prepared` still blocks, because a write at exactly `s_read` would be in the read's snapshot. Otherwise the read waits; it never aborts.
- A waiting leader read is re-checked on the next `min_next_ts` tick of the key's region, and whenever a pending prepared write on the key is released.

**Follower read.** It is served at the replica in the RO transaction's home region, for keys led elsewhere.
- The follower applies the Paxos log in order, so its state is the leader's state delayed by D = 0.5 WRTT.
- On that delayed view, it can serve once two things hold:
  - a write to the key with `s_commit > s_read` has been applied;
  - no write with `s_prepare ≤ s_read` is still pending.
- Only writes to the key itself count. In Spanner any write to the same Paxos group advances a follower, but we don't know the groups, so this is the conservative choice.
- The 8 s periodic `MinNextTS` bump is ignored: it is far too stale for strong reads.

**Request flow** for an RO transaction arriving at the database at `t₀ = t_db_arrival`:

1. **At `t₀`:** assign `s_read`, then call `RequestRoReadLocal(txn)`. Every read key is requested in the transaction's home region:
   - a local key gets a leader read, at its local leader;
   - a remote key gets a follower read, at the local replica.
2. **At `t₀ + D`:** call `RequestRoReadRemote(txn)`. That is the time the request needs to reach the remote leaders. Every remote key not yet read now also gets a leader read at its leader.
3. **Per key, the first of its reads to succeed counts.** For a remote key, that's whichever of the follower read and the remote leader read finishes first. This mirrors a follower that waits for the log to catch up and, in parallel, asks the leader to advance `MinNextTS` on demand (§4.2.4). Hot keys will tend to be read through the follower, cold keys through the leader.
4. **Once every key is read**, the `LockingSystem` reports the transaction in the `LockGrantResult`:
   - in `ro_read_ready_remote_txns` if at least one key was read at a remote leader. The simulator then waits another D for that answer to come back.
   - in `ro_read_ready_local_txns` otherwise, i.e. every key was read at a local leader or at the local follower.
5. **The simulator** applies the compute time and marks the transaction done, then calls `RemoveRoTxn(txn)`, so the `LockingSystem` stops tracking reads that are still pending on the other path.

### Per-key state

- **Current leader state:** every pending `(txn, s_prepare)`, which gives `t_min_prepared`.
- **History for followers:** `leader time → (t_min_prepared, max_applied_commit)`.
  - A new snapshot is written only when either value changes: on prepare, on commit/apply, and on abort. `max_applied_commit` only grows.
  - History is pruned lazily, always keeping the last snapshot from before `now − D` as the baseline.
- **Follower readiness:**
  - when the read is requested at `t₀`, it is checked against the snapshot at `t₀ − D`;
  - after that, only when a newer snapshot of its key becomes visible, i.e. once `now − D` passes the snapshot's time (checked on the ticks). Snapshots recorded in `(t₀ − D, t₀]` are covered too: they are still in the visibility queue at `t₀`, so no scan over the history is needed.
  - The history is needed because a prepare in `(t₀ − D, t₀]` can still have `s_prepare ≤ s_read`, so the current state alone isn't enough.

### Waiting-read indexes

The indexes exist so that a tick touches only the reads that complete, plus the key changes that just became visible. Nothing scales with the number of waiting reads. All three heaps are min-heaps ordered by `s_read`.

1. **Clock-blocked leader reads, one heap per region.** A leader read enters it only if its key has no pending prepared write with `s_prepare ≤ s_read`. On a tick, pop while `s_read ≤ min_next_ts(region)`: every popped read is ready.
2. **Prepare-blocked leader reads, one heap per key.** These are touched only when a prepared write on the key is released. Then pop while `s_read < t_min_prepared(key)`. A popped read is ready if `s_read ≤ min_next_ts`; otherwise it moves into heap 1.
3. **Follower reads, one heap per key, plus a global visibility queue.** Every snapshot also goes into the queue, ordered by snapshot time. On a tick, drain only the entries with snapshot time `≤ now − D`. For each drained key, pop follower reads while `s_read < min(max_applied_commit, t_min_prepared)` in that snapshot.

A region's tick is scheduled only while its heap 1 is non-empty or the visibility queue still holds entries. Idle regions cost nothing. Cost per tick: O(log n) per completed read, plus O(1) per newly visible key change.

## Timing

- **Start:** the transaction starts at `t_db_arrival`, which already includes the 0.5 WRTT client trip for a transaction sent remotely, as for read-write transactions.
- **Request trips:** leader reads on remote keys start D after `t_db_arrival`. Local leader reads and follower reads start at `t_db_arrival`.
- **Waiting:** the waits for `t_safe` (leader) and for the delayed view (follower) are quantized to the `x` ms tick.
- **Answer trip:** after the last key is read, D more if any key was read at a remote leader, else 0.
- **Compute:** then the compute time.
- **No commit:** there is no commit, no commit wait, and no retry, since RO transactions never abort.
- **Compute-time input:** 2PL categories carry no compute time, so RO needs a new input. The plan is a workload-level `compute_time_ms`, required only when there are RO categories.

## Implementation plan

RO tracking is switched on only when the workload has RO categories, i.e. categories with no write keys. With it off, read-write runs execute exactly as today.

1. **`sim_core` clock factory.** Move DSQL's `MakeClock` (sawtooth error + sawtooth uncertainty, one sync offset per region) into `simulations/core/clocks/`. DSQL then calls the shared version.
2. **`2pl/TxnCategory.h`:** `HasWrites()`, computed once in the constructor from the shared `CountKeys`, as in Sunstorm and SSI.
3. **`2pl/Workload.h`:** if any category has no writes:
   - build the shared `SyncedClock` and expose it; this throws if the environment isn't sawtooth;
   - require `compute_time_ms`.

   RO categories still have to carry the phase-latency fields, which may be 0, because RO transactions don't use them.
4. **`2pl/Transaction.h`:** add `s_read` and `s_commit`.
5. **`2pl/LocksOfKey.h`:** add `KeyReadState`:
   - pending prepares `TxnId → s_prepare`;
   - the snapshot history;
   - heap 2 (prepare-blocked leader reads) and heap 3 (follower reads) for this key.

   `LocksOfKey` holds it through a `std::shared_ptr`, null until the key is first touched by RO tracking. That keeps memory flat on the large workloads and keeps `LocksOfKey` copyable for `LockingSystem`'s row construction.
6. **`2pl/LockingSystem.h`:**
   - **`LockGrantResult`:** gains `ro_read_ready_local_txns` and `ro_read_ready_remote_txns`.
   - **RO tracking:** a table of the RO transactions in flight: keys still to read, and whether a key was read at a remote leader.
   - **`RequestRoReadLocal(txn)` / `RequestRoReadRemote(txn)`:** register and check the reads as in the request flow above, and return any newly ready transactions.
   - **Index state:** heap 1 per region and the global visibility queue (see *Waiting-read indexes*).
   - **`MarkPrepared(txn, s_prepare per key, now)`:** adds the pending entries and a snapshot, and pushes the snapshot onto the visibility queue.
   - **`ReleaseLocksInternal`:** learns whether the transaction committed or aborted.
     - It drops the pending entries; on commit it also raises `max_applied_commit` to `s_commit`.
     - It writes a snapshot and pushes it onto the visibility queue.
     - It pops the key's heap 2 as described.
     - Its ready transactions are merged into the returned `LockGrantResult`.
   - **`AdvanceMinNextTs(region, value, now)`:**
     - stores the region's new `min_next_ts`;
     - pops heap 1;
     - drains the visibility queue up to `now − D` and pops the drained keys' heap 3;
     - prunes the history;
     - returns a `LockGrantResult` with any ready transactions, and whether the region still needs ticks.
   - **Stale entries:** reads of transactions removed by `RemoveRoTxn`, or already satisfied by the other path, are skipped lazily when popped.
   - **`RemoveRoTxn(txn)`:** drops the transaction and all of its still-registered reads.
7. **`2pl/Simulator.h`:**
   - **Prepare:** when a transaction becomes write-ready (`ProcessGrantResult`), compute `s_prepare` per key from the clock (the key's region), call `MarkPrepared`, and set `s_commit` to the maximum.
   - **RO arrival:** RO transactions bypass the lock phases entirely.
     - At `t_db_arrival`: assign `s_read` and call `RequestRoReadLocal`.
     - Schedule an `RoReadRemote` event at `t_db_arrival + D`, which calls `RequestRoReadRemote`.
   - **`ProcessGrantResult`** also handles the two new lists:
     - local-ready transactions finish after the compute time;
     - remote-ready transactions finish after D + the compute time.

     It sets `end_timestamp` and calls `RemoveRoTxn`.
   - **`min_next_ts` ticks.** A `MinNextTsTick(region)` event every `x` ms (default 1 ms) updates the region's running maximum of `Earliest()` and calls `AdvanceMinNextTs`.
     - These are the only wake-ups for the clock condition and for follower readiness after the request.
     - A region's next tick is scheduled only while it has clock-blocked leader reads or undrained visibility entries. It is re-armed when a read or a snapshot arrives.
     - Cost: up to `x` ms of extra latency per wait (a pessimistic bias) and about `num_regions / x` events per simulated ms.

## Known simplifications (fix later)

- **Lock release in remote regions.** 2PL releases every lock, and would release every pending prepared entry, at `WritePhaseDone` in all regions at once. A real remote participant applies and releases about 0.5 WRTT later. That's optimistic for reads, and for read-write lock holding as it is today.
- **`s_prepare` taken early.** It is taken when the last write lock is granted in the simulator, which is before the commit request has reached remote participants. `s_prepare` is therefore slightly low, which makes reads wait a little more than needed (conservative).
- **Transaction-level prepare.** Prepare happens per transaction, not per participant: a participant that is prepared in its own region still counts as unprepared until the transaction's last lock is acquired.
