# Sunstorm MRR: stall the snapshot on known PREPARED writers

## Idea

Under MRR, a txn's home region R1 holds a follower replica of every other region's data, which
also carries each region's PREPARED state, 0.5 WRTT late. Before taking its snapshot, a txn checks
whether R1 knows of a PREPARED writer on any of its read keys; if so, it stalls until those resolve
(as seen from R1), then checks again. Only once none is known does it take its snapshot (home = now,
remote = now - WRTT/2, as today).

This targets the aborts of remote reads in `VerifyValidAsyncSnapshotPerRegion`: after the stall,
the remote snapshot lies exactly at the blocker's resolution, so its commit no longer invalidates
the read.

## Visibility rule

With `L = 0` for home keys and `L = WRTT/2` for remote keys, key `k` blocks at `now` iff it had a
PREPARED writer in `k.region` at `now - L`:

- **Home key:** an entry is unreleased.
- **Remote key:** `prepared_at <= now - W/2` and (unreleased or `released_at > now - W/2`).

The second clause matters: a writer that committed in the last W/2 is gone from `writers_local`,
but R1 still sees it PREPARED -- exactly the case that causes today's remote-read aborts.
Entries of the same `txn_id` (earlier attempts) are skipped.

## Data

`LockData`:

```cpp
struct PreparedWriter {
    std::shared_ptr<Transaction> txn;
    double prepared_at_ms;
    std::optional<double> released_at_ms;            // commit or abort in key.region
    std::vector<std::shared_ptr<Transaction>> snapshot_waiters;
};
std::deque<PreparedWriter> prepared_writers;          // in prepared_at order
```

- Appending keeps it sorted by `prepared_at`: events run in time order.
- A key has at most one PREPARED writer at a time (`HasPreparedWriter`), so only the back entry
  can be unreleased, and entries are released in the order they were prepared.
- An entry is removed once every region knows the outcome, at `released_at + W/2` -- for aborts as
  well as commits. Pruned lazily from the front whenever the list is touched; no extra events.

`Transaction`: `int pending_snapshot_blockers{0}`, `bool stalled_once{false}`.

Dependency: each blocker wakes the stalled txn exactly once (every PREPARED entry is eventually
released, by commit or by `Abort()` in all regions), so the counter reaches 0 once all blockers seen
at the check have resolved; then the check runs again.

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

- `Transaction`: `pending_snapshot_blockers`, `stalled_once`.
- `LockData`:
  - the `PreparedWriter` struct and `prepared_writers` deque;
  - `AddPrepared(txn, t)`: append; throw `std::logic_error` if the back entry is still unreleased
    (two PREPARED writers on one key);
  - `MarkReleased(txn, t)`: find `txn`'s unreleased entry, set `released_at`, return and clear its
    `snapshot_waiters`. No entry: do nothing (`Abort()` releases already-released regions; ACTIVE
    writers have no entry);
  - `PruneKnownEverywhere(now, half_wrtt)`: pop from the front while
    `released_at <= now - half_wrtt`.

### 3. ConcurrencyController

Everything here is a no-op unless `track_prepared_writers` is on.

1. **Prepare hooks:**
   - `RequestCommit_Local(txn, t_now)` gets the new parameter; update its one caller in
     `Simulator::RequestCommitLocal`.
   - Where `status_known_to_region[r] = PREPARED` is set (`RequestCommit_Local`,
     `RequestCommit_RemoteRegion`), call `AddPrepared(txn, t)` on each write key in region `r`.
2. **Release hooks:**
   - `releaseLocksOnCommit` needs `t_now` (`Commit` has it).
   - `releaseLocksInRegionOnAbort` needs `t_now`: thread it through `abortTxnInRegion` and
     `Abort()`, plus the `Abort` event in `Simulator`.
   - Call `MarkReleased` on each write key; push each returned waiter onto `snapshot_wakeups_` as
     `(waiter, t + L(key.region, waiter->home_region_id))`.
3. **`ReadSetHasKnownPreparedWriters(txn, now)`** returns
   `std::vector<std::pair<const PreparedWriter*, uint32_t /*key region*/>>`: for each read key,
   prune, then apply the visibility rule.
4. **`StallBehind(txn, blockers)`**: `pending_snapshot_blockers = blockers.size()`; per blocker:
   - unreleased: add `txn` to its `snapshot_waiters`;
   - released: push `(txn, released_at + L)` onto `snapshot_wakeups_`.
5. **`TakeSnapshotWakeups()`**: `std::exchange`, like `TakeWokenWaiters`.

### 4. Simulator events

- `EventType::SnapshotStallWake`. A stalled txn is always ACTIVE, so the loop's ABORTED skip does
  not drop it.
- **`RequestRead_Local`:** with the flag on, run the check first; on blockers, `StallBehind` and
  `break` -- no snapshot, no write step.
- **`SnapshotStallWake`:** `last_woken_ms = now`, decrement the counter; at 0, run the
  `RequestRead_Local` path inline (the check runs again).
- **After each event,** next to `RevalidateWokenWaiters()`, drain `TakeSnapshotWakeups()` into
  `SnapshotStallWake` events.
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

- Step 3.2 changes `Abort()`'s signature, the only edit outside flag-gated code; parameter only,
  no behaviour change, confirmed by step 6.
- Starvation is possible but unlikely: after a commit, waiting writers lose first-committer-wins
  and the next writer prepares >= 1 ms after the release, so the first re-check usually passes.
  After an abort, the woken writer prepares at the same instant and correctly blocks again. A
  reader on several hot keys can keep being re-blocked; the watchdog (step 5) catches a stall that
  never ends.
- Txns without read keys never stall. RO txns do (their remote reads are validated too).
