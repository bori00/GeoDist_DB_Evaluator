# Clock uncertainty and clock error in the DSQL simulator

Design notes, written before implementation. They pin down where DSQL's protocol depends on physical time, so the DSQL simulator can take the same `Environment` as the Spanner (2PL) and Cockroach simulators (introduced in [#29](https://github.com/bori00/GeoDist_DB_Evaluator/pull/29)).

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
3. **[Assumption] `T_commit = latest_a(t_decide) + Δ`, with `Δ = 1 WRTT`.** `Δ` is chosen so that by the time `T_commit` arrives, the write is durable in every region. That lets readers at the present time avoid waiting for cross-region replication. This agrees with the paper's measured in-region SELECT latency in multi-region clusters (Fig. 6/7). Two refinements from the paper:
   - with several adjudicators, take the max of the involved adjudicators' `latest + Δ`;
   - clamp it to be monotone: `T_commit ≥ previous T_commit` on the same adjudicator, or at least on the same keys.
4. **Commit wait**, required by strong SI. Once the adjudicator's confirmation reaches the QP, the QP acknowledges the client only when `earliest_q(t) ≥ T_commit` (§3.2). The wait runs on the QP because it is the node closest to the client, so its clock decides when the commit is actually observable.

The simulator's `AdjudicatorSystem::kTCommitFutureDelta` is already 1 WRTT, but it stamps `T_now + Δ` on true time.

---

## 3. Stall Times caused by the Clock

### 3.1 How long the read waits

Storage is complete up to the point that the stream of updates and heartbeats from the Journals has reached (§4, §5, §2.3). That point is set by the adjudicators' clocks, not by true time.

Under assumption 3, each adjudicator promises "nothing further below `latest_a(now) + Δ`", and that promise reaches storage through the Journal within `Δ`. Every storage node consumes all journals, so it is complete up to `≈ min_a latest_a(t)` over all adjudicators `a`:

```
read_wait = max(0, latest_q(t_start) − min_a latest_a(t_start))
          = max(0, (e_q + ε_q) − min_a (e_a + ε_a))
```

Reads wait only when the reader's latest edge is ahead of some writer's. With a shared, error-free clock the wait is 0. This is consistent with the in-AZ read latencies in Fig. 6.

The consequence is significant: **under pure uncertainty with one shared clock, DSQL reads never wait.** Clock uncertainty then affects only the commit wait (§3.2). A read wait comes only from differences between regions' clocks.

### 3.2 How long the commit waits (Commit Wait Penalty)

The adjudicator decides at `t_decide` and stamps `T_commit = latest_a(t_decide) + Δ`. Its confirmation reaches the QP `t_confirm` later. That delay is the time to make the write durable, plus the trip back to the QP if the adjudicator is in another region.

**[Assumption]** Durability takes 1 WRTT, the round trip of the 2-of-3 Journal quorum to the nearest other region (§2.5). So:
- `t_confirm = 1 WRTT` when the adjudicator is in the QP's region;
- `t_confirm = 1.5 WRTT` when it is in another region, adding 0.5 WRTT for the trip back.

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
- **Adjudicator in the QP's region.** `t_confirm = Δ = 1 WRTT`, so the WAN terms cancel and the commit waits the full `2ε`.
- **Adjudicator in another region.** `t_confirm = 1.5 WRTT`, so the wait is `max(0, 2ε − 0.5 WRTT)`. The trip back hides up to 0.5 WRTT of the `2ε`.

Unlike the read wait, the commit wait does not vanish when the clocks agree. The uncertainty itself is paid, as in Spanner.

---

## 4. Comments

### 4.1 DSQL is exposed to both the error and the uncertainty

Spanner depends only on `ε`, and Cockroach only on `e` ([#29](https://github.com/bori00/GeoDist_DB_Evaluator/pull/29)). DSQL's timestamps are `latest = t + e + ε` and `earliest = t + e − ε`, so both enter:

- **The uncertainty** sets the commit wait (latency). It also sets the read wait through regions' `ε` differences.
- **The error** moves `T_read` against other regions' `T_commit`s. That changes the conflict window, which is what the simulator measures. A slow QP clock reads an older snapshot and aborts more. A fast one waits for its reads instead, and the wait lengthens its execution. The asymmetry mirrors Cockroach's.

The two `Environment` fields are specified independently today. For example, the OU error is Gaussian and unbounded, so nothing enforces `|e| ≤ ε`. The paper's guarantees assume the bounds hold, and the simulator can't model a linearizability violation. **Suggested staging:**
1. Uncertainty only (`e = 0`), mirroring Spanner.
2. Add error once the two fields are made consistent, either by clamping `e` to `±ε` or by rejecting environments that violate the bound.

### 4.2 What changes in the simulator

- **Timestamps.** Stamp `start_timestamp = T_read` and `t_commit = latest_a + Δ` (clamped as in point 3). With a shared clock and `e = 0`, the `ε` shifts on `T_read` and `T_commit` cancel. The conflict window then changes only through the read wait and through clock differences between regions.
- **Read wait.** Delay `PreCommitDecideDone` by the read wait. WO transactions have no reads, so they don't wait.
- **Commit wait.** It holds nothing under OCC, so it does not feed back into contention.
- **Sampling.** Use a dedicated RNG stream, as in Spanner, so zero-clock environments stay byte-identical to the current results.

### 4.3 Open questions

- **Whether `Δ` should be larger than 1 WRTT.** The paper measures commit latency at *"approximately 2x the round-trip time between the nearest pair of regions"* (§2.5, Fig. 6: ≈30 ms against an 11.5–14.4 ms RTT). With `Δ = 1 WRTT`, a commit whose adjudicator is in the QP's region takes about `1 WRTT + 2ε`. A `Δ` that covers delivery to *every* region's storage, not just the quorum, would move the commit wait towards the paper's figure. This concerns the latency baseline, not the clocks, but it fixes `Δ`.
