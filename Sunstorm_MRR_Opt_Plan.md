# Sunstorm MRR: stall the snapshot on known PREPARED writers

## Idea

Under MRR, a txn's home region R1 holds a follower replica of every other region's data, which
also carries each region's PREPARED state, 0.5 WRTT late. Before taking its snapshot, a txn checks
whether R1 knows of a PREPARED writer on any of its *remote* read keys; if so, it stalls until those resolve
(as seen from R1), then takes its snapshot (home = now, remote = now - WRTT/2, as today) without
checking again: one stall round per attempt.

This targets the aborts of remote reads in `VerifyValidAsyncSnapshotPerRegion`: after the stall,
the remote snapshot lies exactly at the blocker's resolution, so its commit no longer invalidates
the read.

## Visibility rule

Only remote read keys (`k.region != home`) can block; home keys never do. A remote key `k` blocks
at `now` iff it had a PREPARED writer in `k.region` at `now - W/2`:

`prepared_at <= now - W/2` and (unreleased or `released_at > now - W/2`).

A stalled txn learns of a release W/2 after it, so it wakes at `released_at + W/2`.

The second clause matters: a writer that committed in the last W/2 is gone from `writers_local`,
but R1 still sees it PREPARED -- exactly the case that causes today's remote-read aborts.
Entries of the same `txn_id` (earlier attempts) are skipped.

## Data

`LockData`:

```cpp
struct PreparedWriter {
    std::shared_ptr<Transaction> txn;
    double prepared_at_ms;
    std::optional<double> released_at_ms;            // commit or abort, everywhere at once
};
std::deque<PreparedWriter> prepared_writers;          // in prepared_at order
```

- Appending keeps it sorted by `prepared_at`: events run in time order.
- A key has at most one PREPARED writer at a time (`HasPreparedWriter`), so only the back entry
  can be unreleased, and entries are released in the order they were prepared.
- An entry is removed once every region knows the outcome, at `released_at + W/2` -- for aborts as
  well as commits. Pruned lazily from the front whenever the list is touched; no extra events.

`Transaction`: `int pending_snapshot_blockers{0}`, `bool stalled_once{false}`,
`bool prepared_somewhere{false}`, `std::vector<std::shared_ptr<Transaction>> snapshot_dependents`.

Dependency: a writer's entries are released all at once, by `Commit` or by `Abort()` in every
region (`abortTxnInRegion` only hits regions where the txn is still ACTIVE, so never an entry). So
the stalled txn registers on the writer itself, in its `snapshot_dependents`, once per distinct
writer.

Wake-up: one `SnapshotRelease` event per released writer that prepared somewhere, at
`released_at + W/2`, scheduled even with no dependents yet. It wakes all of them at once. A reader
that still sees the writer PREPARED after its release (`released_at > now - W/2`) just joins the
dependents: the event is already queued and still in the future. After it fires nobody can join
(`released_at <= now - W/2`: no longer visible). The counter reaches 0 once all blockers seen at
the check have resolved; then the txn takes its snapshot.

## Steps

### 0. Before starting

- Work on `dev_sunstorm_mrr_optimize`.
- Before every build, check that no `*_eval_batch` process is running. Build only into a scratchpad
  directory, never `build/`.
- Build the current `sunstorm_eval_batch` once in the scratchpad as the baseline for step 6.

### 1. Flag (`Workload.h`)

- `bool mrr_stall_snapshot_on_prepared{false}`, parsed in `FromJson` with `root.get(..., false)`.
- Throw `std::runtime_error` if it is set without `multi_region_replication`: without MRR there is
  no follower replica to see prepares through.
- Pass it to the `ConcurrencyController` constructor as `track_prepared_writers` (it currently
  takes `(db, wrtt)`).

### 2. Prepared-writer list (`LockData.h`, `Transaction.h`)

- `Transaction`: `pending_snapshot_blockers`, `stalled_once`, `prepared_somewhere`,
  `snapshot_dependents`.
- `LockData`:
  - the `PreparedWriter` struct and `prepared_writers` deque;
  - `AddPrepared(txn, t)`: append; throw `std::logic_error` if the back entry is still unreleased
    (two PREPARED writers on one key);
  - `MarkReleased(txn, t)`: if the back entry is `txn`'s and unreleased, set `released_at`;
    otherwise do nothing (ACTIVE writers have no entry);
  - `PruneKnownEverywhere(now, half_wrtt)`: pop from the front while
    `released_at <= now - half_wrtt`.

### 3. ConcurrencyController

Everything here is a no-op unless `track_prepared_writers` is on.

1. **Prepare hooks:**
   - `RequestCommit_Local(txn, t_now)` gets the new parameter; update its one caller in
     `Simulator::RequestCommitLocal`.
   - Where `status_known_to_region[r] = PREPARED` is set (`RequestCommit_Local`,
     `RequestCommit_RemoteRegion`), call `AddPrepared(txn, t)` on each write key in region `r`,
     and set `prepared_somewhere`.
2. **Release hooks:**
   - `releaseLocksOnCommit` needs `t_now` (`Commit` has it).
   - `Abort(txn, t_now)`, updating its two callers in `Simulator`. `abortTxnInRegion` needs no
     `t_now`: it only aborts a txn in a region where it is still ACTIVE (its own validation, or an
     ACTIVE victim), so it never releases a PREPARED entry; `Abort()` later releases every region.
   - `ReleasePrepared(txn, t)`, called from both: `MarkReleased` on each write key. The
     dependents are woken by the Simulator (step 4).
3. **`KnownPreparedRemoteWriters(txn, now)`** returns
   `std::vector<const PreparedWriter*>`, one per distinct writer: for each remote read key,
   prune, then apply the visibility rule. The pointers are used at once, by the Simulator's
   stall (step 4).

### 4. Simulator events

- `EventType::SnapshotRelease`, carrying the writer. The writer may be ABORTED, so it is exempt
  from the loop's ABORTED skip, like `TxnArrival`.
- **`CommitTxn(txn)` / `AbortTxn(txn)`:** wrap `cc.Commit` (with the `end_timestamp` / summary
  lines both commit sites duplicated) and `cc.Abort`; then, if `txn->prepared_somewhere`, push a
  `SnapshotRelease` at `now + W/2`. They replace all four call sites (the `Commit` and `Abort`
  events, `RequestCommitLocal`, `ProcessAbortedTransactions`).
- **`RequestRead_Local`:** with the flag on, run `cc.KnownPreparedRemoteWriters` first. On
  blockers, stall and `break` -- no snapshot, no write step. The stall touches no controller
  state, so it lives in the Simulator:
  - `pending_snapshot_blockers = blockers.size()`;
  - per blocker, released or not: add `txn` to `entry->txn->snapshot_dependents`.
- **`SnapshotRelease`:** per dependent, in order: `last_woken_ms = now`, decrement its counter; at
  0, run the `RequestRead_Local` path inline; `stalled_once` skips the check, so it takes its
  snapshot. Then clear the list.
- **Check:** compile; run the existing `sunstorm_sim_tests` (no new tests).

### 5. Watchdog covers stalled txns

- On an attempt's first stall: `active_txns_.Add(txn, now - W/2)`, set `stalled_once`.
- `now - W/2` is never later than the attempt's eventual earliest T_start, so SIREAD cleanup stays
  conservative.
- The snapshot-time `Add` stays as is; the second heap entry is harmless, both are popped once the
  attempt finishes.
- `CheckNoStaleActiveAttempt` then measures a stall from its last wake-up. One blocker resolves
  within the existing limit (2 x (2.5 WRTT + read + compute + write + 1 ms)), so the limit stays.

### 6. Verify

- **Flag off:** baseline vs new binary on <= 3 low-contention Sunstorm MRR workloads at
  WRTT 100 ms; CSVs must be byte-identical.
- **Flag on:** same 3 workloads with the flag added. Expect:
  - no `logic_error`;
  - abort rate of multi-region / remote-read categories down or unchanged;
  - latency up by roughly the stall time;
  - status still CONVERGED.
- Tracked CSVs are not touched.

### 7. Workloads and eval row

- Copy the workload JSONs (not the `seed_*` result dirs) of
  `simulations/sunstorm/HOT_COLD_SIMPLE_WORKLOAD_MRR_WRTT{10,50,100,150,200}ms` to
  `..._MRR_SNAPSHOT_STALL_WRTT*ms`, adding the flag.
- Add a `Sunstorm MRR SnapshotStall` row to `_WRTT_PLAIN_SETS` in `eval_sets/wrtt_sweep.sh`.
- The sweep is run by the user.

### 8. Write-up

- `PR_Sunstorm_MRR_Snapshot_Stall.md`: visibility rule, removal at release + W/2, the blocker
  counter, the watchdog change. Rationale goes there; source comments stay short.

## Notes

- Step 3 changes the signatures of `Abort()` and `RequestCommit_Local()`, the only edits outside
  flag-gated code; parameters only, no behaviour change, confirmed by step 6.
- One stall round per attempt. Re-checking until no writer was visible starved readers on hot
  keys: each wake found a new visible PREPARED writer, and the watchdog, measuring from the last
  wake, never fired. The starving reader froze `t_resolved`, so ABORT_SATURATED could never fire,
  and pinned SIREAD cleanup (seed 271 of `10000tps_10000hot_50MR`, WRTT 100: 7 GB, minutes instead
  of ~30 s). Writers that become visible during the stall can still abort the reader at
  validation.
- Txns without read keys never stall. RO txns do (their remote reads are validated too).
