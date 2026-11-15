# Clock uncertainty and clock error in the DSQL simulator

Design notes for the DSQL simulator's clock model, now implemented. They pin down where DSQL's protocol depends on physical time, so the DSQL simulator takes the same `Environment` as the Spanner (2PL) and Cockroach simulators (introduced in [#29](https://github.com/bori00/GeoDist_DB_Evaluator/pull/29)).

Source: Brooker et al., *Aurora DSQL: Scalable, Multi-Region OLTP* (`DSQL (2).pdf`). The paper spends one section on clocks (§5.6), so parts of the model below are our assumptions. Each one is marked as such.

---

## 1. What the paper says

- **Read timestamp.** *"The transaction start time τ_start is picked directly from the query processor's local clock"* (§5.6). All reads are served *as of* τ_start from MVCC storage (§4).
- **Reads wait for storage to catch up.** *"If the storage node is not current up to τ_start, the reader is made to wait until replication catches up"* (§4). Storage knows it is current once the adjudicators' heartbeats, which travel through the Journal, have passed τ_start: *"adjudicators move their commit points forward in lockstep with the physical clock, ensuring storage knows when it has complete data"* (§5). In a multi-region cluster, *"storage nodes must wait to see that journals from all regions have advanced past the transaction's read timestamp"* (§2.3).
- **Commit timestamp.** The adjudicator picks it, not the QP. *"τ_commit is picked by combining the local clocks and highest observed sequence numbers of all the adjudicators involved"* (§5.6). With several adjudicators, the leader takes *"the max of all τ_a"* (§5.1.1). It is also monotone: an adjudicator *"can't move time backwards"* (§5.6), and it promises not to commit a conflicting transaction at or below a timestamp it has already used (§5.1, step 4).
- **Edge choice.** *"Our clock hardware provides us with error bounds on the true clock time, and the correct edge is chosen in each case to preserve correctness"* (§5.6). The paper names the failure modes but doesn't say which edge is used where:
  - τ_start too **low** breaks linearizability, because the reader misses a commit it has already been told about.
  - τ_start too **high** makes reads wait for heartbeats. That costs latency, not correctness.
  - τ_commit too **high** compared to the true time at which the client observes the commit breaks linearizability, because a reader that starts after the acknowledgement misses the commit. A future τ_commit is therefore safe only if the acknowledgement waits until τ_commit has passed, which is the commit wait in point 4 of §2.
- **Bounds are assumed to hold.** Skew beyond the bounds costs linearizability, not isolation, and AWS *"treat[s] any clock skew as a failure"*.

## 2. The model

Notation: region `r`'s clock reads `C_r(t) = t + e_r(t)` at true time `t` and advertises bound `ε_r(t)`. So `latest_r = C_r + ε_r` and `earliest_r = C_r − ε_r`. The bounds hold iff `|e_r| ≤ ε_r`. `q` is the QP's region, `a` an adjudicator's region, and `Δ` the commit-timestamp future delta.

1. **`T_read = latest_q(t_start)`.** This is the smallest timestamp guaranteed not to be in the past, so a transaction that starts after another one was acknowledged still sees it. It follows from the §5.6 failure modes. The paper doesn't state it outright.
2. **The read waits** until storage is complete up to `T_read`. Storage learns how far it is complete from the Journals' stream of updates and heartbeats (§3.1).
3. **[Assumption] `T_commit = latest_a(t_decide) + Δ`, with `Δ = 1 WRTT + 6 ms`.** `Δ` is chosen so that by the time `T_commit` arrives, every region's storage has the write, has saved it to disk, and knows it is committed. The 6 ms is the time to save the data on disk. 1 WRTT covers the replication if the Journal's cross-region replication sends each region's acceptance to all regions, not just to the leader. The entry reaches every region after 0.5 WRTT, and every acceptance reaches every region by 1 WRTT. This lets readers at the present time avoid waiting for cross-region replication. This agrees with the paper's measured in-region SELECT latency in multi-region clusters (Fig. 6/7). Two refinements from the paper:
   - with several adjudicators, take the max of the involved adjudicators' `latest + Δ`;
   - clamp it to be monotone: `T_commit` is never below a commit timestamp already used in any region the transaction involves (§3.2).
4. **Commit wait**, required by strong SI. Once the adjudicator's confirmation reaches the QP, the QP acknowledges the client only when `earliest_q(t) ≥ T_commit` (§3.2). The wait runs on the QP because it is the node closest to the client, so its clock decides when the commit is actually observable.

In the simulator, `Δ` is `AdjudicatorSystem::kTCommitFutureDeltaWRTTMultiplier` WRTTs (1.0) plus `kDiskWriteMs` (6 ms), and `T_commit` is stamped from the clock of the transaction's home region (§3.2), no longer from true time. Since `PR_dsql_per_region.md`, each remote region's adjudicator also proposes `latest_a + Δ` when the request reaches it, 0.5 WRTT earlier, and `T_commit` is the max of the home stamp and those proposals. A workload's `crossbar_delay_ms` is added to `Δ` (`PR_dsql_crossbar_delay.md`).

---

## 3. Stall Times caused by the Clock

### 3.1 How long the read waits

Storage is complete up to the point that the stream of updates and heartbeats from the Journals has reached (§4, §5, §2.3). That point is set by the adjudicators' clocks, not by true time.

Under assumption 3, each adjudicator promises "nothing further below `latest_a(now) + Δ`", and that promise reaches storage, and is saved there, after `Δ`. So at `t_start`, the promise storage holds from region `a` is the one issued `Δ` earlier, `latest_a(t_start − Δ) + Δ`. Every storage node consumes all journals, so the read waits for the most lagging region, the home region included. Both sides are compared on their `latest` edge:

```
read_wait = max(0, max_a [ latest_q(t_start) − (latest_a(t_start − Δ) + Δ) ])
          = max(0, max_a [ (e_q + ε_q)(t_start) − (e_a + ε_a)(t_start − Δ) ])
```

The second form is what the simulator evaluates (`AdjudicatorSystem::ReadStallMs`), so a perfect clock gives exactly 0. The transaction's `PreCommitDecideDone` is delayed by `read_wait`, and a retry reads afresh at its own start time. A transaction without reads does not wait. A transaction's home region, the QP's region, is where its keys are, or a random region if they span several (as for Spanner).

> **_NOTE:_** This is an approximation. The question the read really asks is when region `a`'s data for timestamp `T_read` arrives. That is set by the true time `t*` at which `a`'s clock handed out `T_commit = T_read`, i.e. `latest_a(t*) + Δ = T_read`. The data then arrives `Δ` after `t*`. We instead look at `a`'s clock at a fixed point, `Δ` before the read, and ask whether its promise from then already covers `T_read`. The two coincide only while `latest_a` advances at exactly the rate of true time. A ramping uncertainty, a drifting error, or a sync between `t*` and the read makes them differ slightly. We accept that to keep the computation cheap. The exact version has to invert every region's clock on every read, solving `latest_a(t*) + Δ = T_read` for `t*`. `latest_a` is a sawtooth that jumps back at each sync and drifts differently in every interval, so that means searching over its sync intervals, and the solution need not be unique. The approximation costs one clock reading per region per read.

Reads wait when the reader's latest edge now is ahead of some region's latest edge `Δ` earlier. Two things produce that:
- **Growth of a clock's latest edge over the last `Δ`.** Even a region's own clock does this, as its uncertainty ramps or its error drifts: `(ε + e)(t) − (ε + e)(t − Δ)`. For the uncertainty alone that is `(max_epsilon − base_epsilon) · Δ / sync_interim_time`, e.g. 0.64 ms for 1 → 7 ms over 1000 ms at 100 ms WRTT (`Δ` = 106 ms). A sync within the last `Δ` drops the older edge's lead instead, and removes that region's stall.
- **Differences between regions' clocks**, through their errors and their sawtooths' phases.

With a perfect clock the wait is exactly 0, and with microsecond-accurate clocks it stays tiny. That is consistent with the in-AZ read latencies in Fig. 6.

### 3.2 How long the commit waits (Commit Wait Penalty)

The adjudicator decides at `t_decide` and stamps `T_commit = latest_a(t_decide) + Δ`. Its confirmation reaches the QP `t_confirm` later. That delay is the time to make the write durable, plus the trip back to the QP if the adjudicator is in another region.

**[Assumption]** Durability takes 1 WRTT + 6 ms: the round trip of the 2-of-3 Journal quorum to the nearest other region (§2.5), plus saving the data on disk. So:
- `t_confirm = 1 WRTT + 6 ms` when the adjudicator is in the QP's region;
- `t_confirm = 1.5 WRTT + 6 ms` when it is in another region, adding 0.5 WRTT for the trip back.

The QP then holds the acknowledgement until `earliest_q ≥ T_commit`. Step by step:

1. **The commit timestamp, in true time.** The adjudicator's clock reads `C_a(t_decide) = t_decide + e_a`, so
   ```
   T_commit = latest_a(t_decide) + Δ = t_decide + e_a + ε_a + Δ
   ```
2. **The confirmation arrives** at true time `t_c = t_decide + t_confirm`.
3. **The QP's earliest edge** at true time `t` is
   ```
   earliest_q(t) = C_q(t) − ε_q = t + e_q − ε_q
   ```
   `e_q` and `ε_q` are treated as constant during the wait, so `earliest_q` advances at the same rate as true time.
4. **The acknowledgement** goes out at the first `t ≥ t_c` with `earliest_q(t) ≥ T_commit`:
   ```
   t + e_q − ε_q  ≥  t_decide + e_a + ε_a + Δ
   ⇔  t  ≥  t_decide + Δ + (e_a + ε_a) − (e_q − ε_q)
   ```
   so
   ```
   t_ack = max(t_c,                   t_decide + Δ + (e_a + ε_a) − (e_q − ε_q))
         = max(t_decide + t_confirm,  t_decide + Δ + (e_a + ε_a) − (e_q − ε_q))
   ```
5. **The commit wait** is the time between the confirmation arriving and the acknowledgement. Substituting `t_c = t_decide + t_confirm`, the `t_decide` terms cancel:
   ```
   commit_wait = t_ack − t_c
               = max(t_decide + t_confirm,  t_decide + Δ + (e_a + ε_a) − (e_q − ε_q)) − (t_decide + t_confirm)
               = max(0,  Δ − t_confirm + (e_a + ε_a) − (e_q − ε_q))
   ```
   Equivalently, `commit_wait = max(0, T_commit − earliest_q(t_c))`. This is how far the QP's earliest edge still has to advance when the confirmation arrives.

With a shared, error-free clock (`e_a = e_q = 0`, `ε_a = ε_q = ε`), this reduces to `max(0, 2ε + Δ − t_confirm)`:
- **Adjudicator in the QP's region.** `t_confirm = Δ = 1 WRTT + 6 ms`, so the WAN and disk terms cancel and the commit waits the full `2ε`.
- **Adjudicator in another region.** `t_confirm = 1.5 WRTT`, so the wait is `max(0, 2ε − 0.5 WRTT)`. The trip back hides up to 0.5 WRTT of the `2ε`.

Unlike the read wait, the commit wait does not vanish when the clocks agree. The uncertainty itself is paid, as in Spanner.

In the simulator:
- **Commit timestamp** (`AdjudicatorSystem::CommitTimestampMs`). `T_commit` is the adjudicator clock's `latest` at the decision, plus `Δ`. It is clamped so that it is never below the last `T_commit` used in any region the transaction involves: its home region and the regions of the keys it writes (point 3's second refinement). Committing raises each of those regions' floor to the new `T_commit`, so every later writer of a key starts at or above the key's last commit, whichever region it is homed in. The clock can step back at a sync (§4.1), so the adjudicator has to enforce this itself: it *"can't move time backwards"* (§5.6). **[Assumption]** The transaction is adjudicated in its home region, so that region's clock stamps it. In the paper, the adjudicators owning the written keys stamp it with the max of their clocks. The floors above bring those regions' past commit timestamps in, but not their current clock readings, so `T_commit` can differ from the paper's by the clock difference between regions.
- **Conflicts.** A transaction aborts if one of its write keys was committed after its `T_read`.
- **Commit wait** (`AdjudicatorSystem::CommitWaitMs`). The confirmation reaches the QP the category's `post_commit_latency_ms` after the decision; that is `t_confirm`. The commit wait is added after it, so the transaction ends at `t_decide + t_confirm + commit_wait`. Read-only transactions have no `T_commit` and do not wait.

---

## 4. Comments

### 4.1 DSQL is exposed to both the error and the uncertainty

Spanner depends only on `ε`, and Cockroach only on `e` ([#29](https://github.com/bori00/GeoDist_DB_Evaluator/pull/29)). DSQL's timestamps are `latest = t + e + ε` and `earliest = t + e − ε`, so both enter:

- **The uncertainty** sets the commit wait (latency). It also sets the read wait through regions' `ε` differences.
- **The error** moves `T_read` against other regions' `T_commit`s. That changes the conflict window, which is what the simulator measures. A slow QP clock reads an older snapshot and aborts more. A fast one waits for its reads instead, and the wait lengthens its execution. The asymmetry mirrors Cockroach's.

The paper's guarantees assume the bounds hold, and the simulator can't model a linearizability violation. So DSQL reads its clock through `sim_core::SyncedClock`, and loading the environment rejects any error that could exceed the uncertainty:
- **Error.** A sawtooth. Every `sync_interim_time_ms` (1000 ms) it restarts at `sync_error_ms`, then drifts linearly. Over one interval each region drifts by a fixed amount of its own, with a magnitude in `[min_drift_ms, max_drift_ms]`: positive (a fast clock) for an odd region id, negative (a slow clock) for an even one. It varies by up to `±per_interval_jitter_ms` in each interval. The magnitude is drawn once, from a fixed seed, so a run is reproducible. Regions also differ through their sync times. Region `r` syncs at `sync_offsets_ms[r] + k · sync_interim_time_ms`; without `sync_offsets_ms`, each region gets a fixed pseudo-random offset, which is what Spanner's sawtooth uncertainty still uses. The error and the uncertainty must give the same offsets, and DSQL requires one per region.
- **Uncertainty.** DSQL requires a sawtooth. It must share the error's sync interval. It is then enough to check the two ends of an interval: `|sync_error_ms| ≤ base_epsilon_ms`, and `|sync_error_ms| + max_drift_ms + per_interval_jitter_ms ≤ max_epsilon_ms`.

The environment itself also accepts a sawtooth error over a distribution uncertainty, provided the worst-case `|error|` does not exceed the distribution's smallest value. DSQL rejects that pairing. The clock can be read for any region at any time, in any order.

The clock is not monotone: a sync resets both sawtooths, so `Now()` and `latest` can step back, as a real clock's can. Anything that must never go backwards, such as the adjudicators' commit timestamps, enforces that itself.

### 4.2 What changes in the simulator

- **Timestamps.** Conflicts compare `T_read` with `T_commit = latest_a + Δ` (clamped as in point 3). With a shared clock and `e = 0`, the `ε` shifts on `T_read` and `T_commit` cancel. The conflict window then changes only through the read wait and through clock differences between regions.
- **Read wait.** Delays `PreCommitDecideDone`. WO transactions have no reads, so they don't wait.
- **Commit wait.** Delays the transaction's end. It holds nothing under OCC, so it does not feed back into contention.
- **Latency.** DSQL is a transaction-list simulator, like 2PL and Cockroach. Latency is measured per transaction, from the first attempt's start to the end of the last, so it includes both waits and every retry. Runs stop on the same convergence criteria, including latency stability.
- **Sampling.** The clock is two sawtooths, pure functions of region and time, so reading it draws no random numbers. The home region of a multi-region transaction comes from its own RNG stream, as in Spanner. Before the move to Family A (§5), a zero-clock environment reproduced the earlier results byte for byte.

---

## 5. Moving DSQL to Family A

DSQL used to be a Family B simulator, like SSI and Sunstorm: it measured abort rates and computed the latency percentiles analytically from the phase latencies. It is now a Family A simulator, like Spanner and Cockroach: every transaction's latency is measured, and runs stop on the same convergence criteria, latency stability included. The clock stalls of §3 made this necessary, since they vary per transaction and per attempt.

### 5.1 What changed

- **Measured latency.** Each transaction's latency runs from its first attempt's start to the end of its last attempt, so it includes the read waits, the commit wait and every retry. DSQL writes the same result CSVs as Spanner and Cockroach.
- **Convergence.** The simulator runs on `sim_core::ConvergenceDriver`: abort-rate saturation, then latency stability and throughput, then the time cutoff. Its timing follows Spanner's, scaled with the request rate so that low-rate workloads still fill their windows. The stability window is `max(5 s, time for 100 transactions)`, and the saturation window and the check interval are a fifth of it. The cutoff is `max(100 s, time for 3 · min_txns_stability transactions of the rarest category)`. Spanner's floor is 1000 s; this only matters for runs that neither converge nor saturate.
- **Retries.** An aborted attempt is retried `post_abort_latency_ms` later, from the same home region, with a fresh `T_read`. The retry replaces the aborted attempt in the transaction list, so the list holds each transaction's latest attempt.
- **Aborts without restarts.** When the workload does not restart aborted transactions, an abort ends the transaction at the decision, as in Cockroach, so the convergence checks do not treat it as still in flight.
- **Simultaneous events.** Events at the same timestamp are processed in the order they were scheduled. Ties are common (whole-millisecond latencies, a fixed arrival grid), and their order decides which of two simultaneous commits on a key wins.
- **No locks.** DSQL holds no locks, so it is never pruned for lock over-subscription and records no waiting queues. A workload is only pruned when the run at the next lower WRTT saturated.
- **Clock stalls.** DSQL also writes `clock_stall_results.csv`: per category, the read wait and the commit wait of the transactions whose latency is measured (completed, started in the steady-state window), with the same statistics as `latency_results.csv`. Both are those of the transaction's last attempt, the one that commits; earlier, aborted attempts are not counted. Read-only transactions have no commit wait.
- **Removed.** DSQL's analytical latency calculator and its test.

### 5.2 Impact on the latency

Compared on the `no_clock_error` environment, at every WRTT, against the old Family B results (kept in `model_B_old_results/`, §6). These runs used `Δ = 1 WRTT`, before the 6 ms disk write was added to it. Each workload's latency is averaged over its transaction mix: the single-region transactions weighted by `1 − MR_pct`, the multi-region ones by `MR_pct`. Workloads are compared where both runs converged.

- **Uncontended workloads are unchanged.** Every workload with little contention has exactly the same latency in both models, so the median change is 0 at every WRTT and for every metric.
- **The average barely moves.** The mean change of the average latency is +0.7% to +2.4% depending on WRTT, and the p50 moves by less than 1% on average.
- **The tail grows, more so at longer round trips.** The p99:

  | WRTT | workloads | mean change | 90th percentile of the change | changed by > 5% | largest |
  |---|---|---|---|---|---|
  | 10 ms | 168 | +5.5% | +28% | 20% | +68% |
  | 50 ms | 157 | +12.2% | +47% | 29% | +271% |
  | 100 ms | 153 | +14.7% | +57% | 34% | +117% |
  | 150 ms | 150 | +19.3% | +62% | 36% | +206% |
  | 200 ms | 144 | +21.3% | +68% | 39% | +268% |

  The largest increases are single-region workloads at 1000-10000 tps with at most 5000 hot keys. The worst group is WRTT 200 ms at 0% multi-region, with a mean p99 increase of +40%.
- **Why.** The abort rates agree attempt by attempt between the two models, so conflict detection is unchanged. The difference is how retries were modelled. The analytical model applied the first-attempt abort rate to every retry, but a retry aborts much more often. A commit's `T_commit` lies `Δ` in the future, and these workloads retry immediately, so a retry that starts within that window reads below the winner's `T_commit` and fails the conflict check again. For `1000tps_100hot_0MR` at WRTT 50 ms, the first attempt aborts 62% of the time and later attempts about 90%. The analytical p99 was 176 ms (10 attempts); the measured one is 653 ms. The window grows with `Δ`, which is why the increase grows with WRTT. Where retries abort less often than first attempts, the analytical model overestimated instead: the p99 falls by up to 18%.
- **Tails the analytical model could not bound.** 5 workloads had an infinite old average or p100, from the capped retry tail. Their measured values are finite.
- **Convergence status.** 10 of the 875 workloads changed status. 5 converged before and saturate now, and 3 at WRTT 150 ms went the other way; at WRTT 200 ms, one no longer converges and one saturates instead of falling short of its throughput. The 3 at WRTT 150 ms are borderline: saturation is decided per transaction category, and their small multi-region category aborts 90-94% of its first attempts in the new runs, close to the 99% threshold. In both models, no workload saturates at one WRTT and converges at a higher one.

The size of the tail increase depends directly on two assumptions: `Δ` (§2, point 3) and retrying without backoff.

---

## 6. Environments

DSQL reads its clock from the same environment files as Spanner and Cockroach. It requires both the error and the uncertainty to be sawtooths, synchronising every 1000 ms (§4.1).

- **`no_clock_error`.** Both sawtooths are zero, so the clock is perfect: no read waits, and a commit waits only if its `T_commit` is ahead of the confirmation.
- **`clock_pattern_1`, `clock_pattern_2`, `clock_pattern_3`**, each in two sync schedules: `_shifted_sync`, with the regions syncing at 0, 333 and 666 ms into each interval (`"sync_offsets_ms": [0, 333, 666]`), and `_in_sync`, with all of them syncing together (`[0, 0, 0]`). Syncing together removes the differences between regions' sync times, so a read waits only for its own clock's growth over the last WRTT and for the regions' differing drifts. The uncertainty is the sawtooth of Spanner's `clock_pattern_1_2`, `2_2` and `3_2`: from 0.2 to 0.8 ms, from 1 to 7 ms and from 10 to 70 ms over each interval. The error restarts at 0 at every sync. Over an interval each region drifts by 60% to 80% of `max_epsilon_ms`, fast or slow (`min_drift_ms`, `max_drift_ms`), varied by up to 20% of it per interval (`per_interval_jitter_ms`). So the error can reach the full uncertainty just before a sync, but never exceed it. Regions 0 and 2 run slow and region 1 fast: −0.55, +0.51 and −0.52 ms per interval for pattern 1, −4.80, +4.48 and −4.53 ms for pattern 2, and −48.0, +44.8 and −45.3 ms for pattern 3.

| pattern | uncertainty (ms) | min_drift_ms – max_drift_ms | per_interval_jitter_ms |
|---|---|---|---|
| 1 | 0.1 → 0.7 | 0.42 – 0.56 | 0.14 |
| 2 | 1 → 7 | 4.2 – 5.6 | 1.4 |
| 3 | 10 → 70 | 42 – 56 | 14 |

`clock_max_offset_ms` is set to 500 ms, as in the other environments; DSQL does not read it.

Each DSQL workload set keeps its workloads in its root folder, and one subfolder per environment holds that environment's `environment.json` and receives its results. The old Family B results are in `model_B_old_results/`. The WRTT sweep (`eval_sets/wrtt_sweep.sh`) runs DSQL under `no_clock_error` at every WRTT, and under the six clock patterns (`_shifted_sync` and `_in_sync`) at WRTT 100 ms only, without pruning, as there are no lower-WRTT results for them. The clock-pattern folders exist only in the WRTT 100 ms set.

`simulations/dsql/CLOCK_SAMPLE_PLOTS/` holds one self-contained folder per environment (all seven), with two low-contention workloads (10 and 1000 tps), for `eval_sets/clock_sample_plots.sh`. Under `--plot-clock-samples`, DSQL logs the home region's uncertainty and error at every read timestamp, and the plot stacks the two over a shared time axis.
