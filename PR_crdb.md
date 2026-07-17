# Pull Request: CockroachDB Latency & Abort Rate Estimators

This pull request implements the CockroachDB (CRDB) latency and abort rate estimation model under concurrency control (CC) with Hybrid Logical Clock (HLC) clock drifts.

---

## 1. Overview
The model estimates the impact of transactions colliding on read and write intents across geodistributed regions. 

In CRDB, each transaction gets a timestamp T (HLC) based on the clock of its main compute node, but drifts between different nodes are possible. The concurrency control mechanisms ensure that in the end transactions are executed as if they were executed in the order given by their timestamps. 

Overall, contention in CockroachDB is modeled through three major mechanisms:
1. **Read Refreshes**: triggered when a transaction needs to push its timestamp forward due to ordering anomalies with other transactions. The transaction needs to re-read all the keys at timestamp T' and verify that no changes have happened between timestamp T and T' (and mark the new read timestamps). If any changes have happened, then the transaction gets aborted. 
2. **Stalls**: triggered when a transaction needs to wait for an uncommitted write intent with a lower timestamp.
3. **Write-Write Deadlock Aborts**: Triggered when concurrent write transactions attempt to acquire write locks on overlapping keys in different orders, leading to deadlock cycles.

### Overview of assumptions

* We assume that a read refresh always takes one extra WRTT (~200ms) for a multi-region transaction and kInRegionTxnReadTimeMs (~6ms) for other transactions. 
This is based on our understanding that all read-shard leaseholders need to be contacted again and the response must be received before proceeding

### Overview of simplifications

* As usual, we only consider transactions which first read some keys, then they compute the write set and then they write the write set. So no interleaved reading and writing is modeled.
* We do not allow cascading read refreshes. If by the time a read refresh would be resolved another read refresh would become necessary, we consider the transaction to be aborted
  * As a consequence, a transaction can incur at most 2 read refreshes, one when attempting to read and one when attempting to write
* For the deadlock aborts: we consider only the cycles of length 2. Note: studies show that ~90% of the deadlock cycles in a dependency graph are of length 2: 
  * Baldoni, Roberto, and Silvio Salza. "Deadlock detection in multidatabase systems: a performance analysis." DIstributed Systems Engineering 4.4 (1997): 244-252.
  * Zhang, Rongrong, et al. "HAWK: A Workload-driven Hierarchical Deadlock Detection Approach in Distributed Database System." Proceedings of the VLDB Endowment 18.10 (2025): 3682-3694.

### A few notes on the modelling complexities

Deciding when a transaction would get a read refresh, when a read refresh would fail or when stall times would be introduced is a fundamentally more complex problem in CockroachDB compared to let's say Spanner. The key reason is that
* In Spanner, a transaction A only conflicts with other concurrent transactions which hold a specific type of a lock at the moment when A wants to acquire them. To model this, we need to represent how many transactions of a type T hold a lock of type L at any time, as this number is roughly constant over time given a constant TPS
* In CRDB, a common cause of a conflict between transaction A and transaction B is: they attempt to accomplish an operation on a shared key in the opposite order compared to their timestamp-ordering
  * e.g. if a transaction A with timestamp T1 attempts to read key K after transaction B with timestamp T2 > T1 already overwrote its value, then a conflict occurs which triggers a read refresh (transaction A must push its timestamp to > T2)
--> As a consequence, we generally need to model the **real-time vs assigned timestamp mismatches**. 
It's important to know that these mismatches don't only occur due to clock desynchronisation. 
* e.g. if transaction B is an SR transaction which never gets stalled, but transaction A is a multi-region transaction: even though transaction A started before B in real time and got timestamp T1 < T2, by the time its request gets to the other region to reads key k, transaction B has already committed (as it's runtime is much lower)

TODO(bori00): add a drawing for this :))

---

## 2. Architecture & Components

### 2.1. Baseline Model (`CockroachNetworkingOnlyLatencyAndAbortEstimator`)
* Defines network-only baseline latencies under no contention.
* Divides transactions into distinct categories based on access type (`RO`, `RW`, `WO`), locality to the coordinator (`Local`, `Remote`), and replication configuration (`SRR`, `MRR`).
  * A transaction is `Local` if it accesses data only in the coordinator's region, i.e. is SR-Home. Else, it is `Remote`
* Provides the base phase split:
  * `no_contention_phase_1`
  * `read_timestamp_marked`: once the read timestamp has been marked, some contention is created, as no more writes can succeed on the same key with a lower timestamp
  * `write_intent_stored`: once the write intent is stored, even more contention is created, as reads may need to wait for this write intent to succeed, etc.
  * `no_contention_phase_2`; anything that happens after the write is committed

### 2.2. Concurrency Control Model (`CockroachWithCCLatencyAndAbortEstimator`)
* Eagerly computes additional stall times, read refresh triggers, read refresh failure aborts, and deadlock abort rates.
* Integrates baseline networking latencies with additional contention overheads to produce the final transaction success latencies, abort latencies, and abort rates.
---

## 3. Concurrency Control Modeling

### 3.1. A summary of the CockroachDB CC rules
All of these are from the original CRDB paper, to the best of our understanding:
* **First Read Refresh Trigger (Read Attempt)**: 
  * Applicable to transactions that read keys (`RW` or `RO`)
  * Triggered during the read phase if a concurrent transaction has written to the same keys (committed write or write intent) with a logically higher timestamp, within the uncertainty window.
* **Second Read Refresh Trigger (Write Attempt)**: 
  * Applicable to transactions that write keys (`RW` or `WO`)
  * Triggered during the write phase if 
    * a concurrent transaction has read the same keys with a logically higher timestamp
    * a concurrent transaction has committed a value on the same keys with a logically higher timestamp
* **Stall Time**:
  * Applicable to any transactions (`RW`, `WO` or `RO`)
  * Triggered during the read phase (WR conflict) or the write phase (WW conflict) if a concurrent transaction has an uncommitted write intent on the same keys with a logically lower timestamp
* **Uncertainty Window Shrinking**: Because the end of the uncertainty window is fixed in physical time, if the transaction's logical read timestamp is pushed forward by a read refresh, the remaining uncertainty window length relative to the new logical timestamp shrinks:
  $$\text{RemainingUncertaintyWindow} = \text{kUncertaintyWindowMs} - \text{TotalPush}$$

### 3.1.1. Implementation Details of CC Rules

The concurrency control rules are computed using a set of dedicated helper functions, unified inside the core pipeline method `ComputeAdditionalLatenciesAndAbortRateDueToReadRefreshFail()`.

#### 1. Core Pipeline: `ComputeAdditionalLatenciesAndAbortRateDueToReadRefreshFail()`
This method coordinates the lifecycle of a transaction across its **read** and **write** phases, to get the total additional latency due to read refreshes and stall times (compared to the networking only model):
* **Read Phase**:
  1. Calls `GetProbOfReadRefreshTrigger()` for `OperationToExecute::READ` to evaluate the probability of a timestamp push during read lock acquisition. This returns a set of candidate push-amount scenarios.
  2. For each push scenario, it evaluates whether the read refresh succeeds or aborts:
     * **Failure Aborts**: Calls `GetProbOfReadRefreshFailing()` to determine the probability that a blocker transaction committed a write in the logical interval.
     * **Cascading Aborts**: Calls `GetProbOfReadRefreshTriggerBeyondGivenTimestamp()` to check if a subsequent conflict pushes the logical timestamp beyond the original uncertainty window.
  3. Computes the transaction stall time using `GetStallTimeDistributionForWaitingForWriteIntent()`.
* **Write Phase**:
  1. Advances the logical time to the write attempt stage, accounting for the average read stall and read refresh latency.
  2. If the transaction writes (`WO` or `RW`), it calls `GetProbOfReadRefreshTrigger()` for `OperationToExecute::WRITE` to determine if a write conflict pushes the logical timestamp.
  3. Computes the write-phase stall distribution using `GetStallTimeDistributionForWaitingForWriteIntent()`.
  4. Convolves the read and write stall distributions to yield the total stall latency, and adds the total read refresh-caused delays to get the total additional latency. 

#### 2. Refresh Trigger: `GetProbOfReadRefreshTrigger()`
Estimates the probability distribution of logical timestamp pushes:
* **For `OperationToExecute::READ` (WR Conflicts)**: A read refresh is triggered if a concurrent transaction writes to the same key with a higher logical timestamp within the uncertainty window ($0 < \text{Logical}_{\text{blocker}} - \text{Logical}_{\text{our}} < \text{uncertainty\_window\_length\_ms}$).
* **For `OperationToExecute::WRITE` (RW/WW Conflicts)**: A write refresh is triggered if a concurrent transaction has read the key with a higher logical timestamp (RW) or committed a value (WW).
* Under each clock drift scenario in `hlc_error_patterns`, it calculates the real-time range of conflicting blocker starts, computes the concurrent blocker transaction count, and evaluates conflict probability.

#### 3. Refresh Failure Check: `GetProbOfReadRefreshFailing()`
Evaluates whether a logical timestamp push is invalid (resulting in a transaction abort). A read refresh fails if a concurrent transaction committed a write to the read keys with a logical timestamp in $(0, \text{new\_timestamp\_ms})$. It maps the physical overlap interval and uses the conflict probabilities to evaluate the chance that at least one such transaction committed.

#### 4. Cascading Refresh Check: `GetProbOfReadRefreshTriggerBeyondGivenTimestamp()`
Determines the probability that a cascading conflict pushes the logical timestamp beyond the timestamp to which a push was already triggered.

#### 5. Stall Evaluation: `GetStallTimeDistributionForWaitingForWriteIntent()`
Estimates the probability and duration of physical stalls when encountering uncommitted write intents. A stall is triggered if the blocker's logical timestamp is lower than ours ($\text{Logical}_{\text{blocker}} - \text{Logical}_{\text{our}} < 0$). Under each clock drift scenario, it checks if the blocker started before ours logically, and computes the blocker commit delay (the remaining time until the blocker commits), convolving these delays into a discrete latency distribution.

#### 6. Note on Joint Physical Time and Logical Timestamp Tracking for all the above helper functions
In CockroachDB, the outcome of a conflict (whether it triggers a stall, a read refresh, or no conflict at all) depends on the interplay between **physical time** and **logical timestamps** under **relative clock drift**:
* **Physical Time  = Real Time(`since_txn_start_ms`)**: Physical time bounds the start times of concurrent blockers. `since_txn_start_ms` tells us how much physical time has gone by since the timestamp of our transaction was True.
* **Logical Timestamps & Clock Errors (`hlc_error_patterns`)**: Determines the serialization outcome of the conflict. While physical time dictates *concurrency*, HLC timestamps dictate *ordering*. A relative clock error $e$ shifts the logical difference:
  $$\text{Logical}_{\text{Blocker}} - \text{Logical}_{\text{Our}} = (T_{\text{Blocker, Physical}} - T_{\text{Our, Physical}}) + e$$
* If the logical difference is **positive** ($> 0$), the blocker is logically ahead. If it's within the uncertainty window, we must perform a **read refresh** (logical push).
* If the logical difference is **negative** ($< 0$), the blocker is logically behind, and we must **stall** waiting for its write intent to commit.
* Therefore, the estimator must track both physical time (to count active concurrent transactions of each txn type in each potentially conflicting transaction stage (reading, writing, etc.) and logical timestamps with clock error distributions (to partition conflicts into stalls vs. read refreshes).

### 3.2. Deadlock Abort Model (Write-Write Cycles of Length 2)

#### Conflict Evaluator Extension
* Implemented `ConflictProbEvaluator::EvaluateAtLeastTwoKeys`: which attempts to estimate the probability that two transactions conflict on at least 2 keys - which is a precondition of them forming a WW dependency cycle)
  * For now we just use a very rough estimate: the square of the single-key conflict probability (this would only be true if the keys accessed by a transaction would be independently selected)
  * Returns `0.0` conflict probability if either the blocker or blocked transaction does not access at least two keys of the types required for a specific conflict type (RW, WR, WW).

#### Estimating the number of concurrent transactions which can end up in a WW cycle
We estimate the time window in which transaction B can enter the write stage such that it potentially forms a WW deadlock cycle with transaction A (evaluated per transaction type pair). Thus, we can estimate how many such transactions B are expected to form a cycle with A:
* **For MR & MR Pairs (Dual Contributions)**:
  Multi-Region transactions can deadlock in two distinct ways:
  1. **Wide (Cross-Region) Deadlocks**: Occur when transactions homed in different regions attempt to acquire locks across multiple regions. Because lock requests take time to travel, if they start within **1 WRTT** (`environment::kWRTTMs`) of each other, they can lock their local keys first and then get stuck waiting on each other's remote keys. The probability of them having different home regions is $\frac{R-1}{R}$. We (conservatively) estimate the probability of both of them accessing data in each other's home region by $\frac{1}{R^2}$ Thus, this wide-concurrency contribution is scaled by a factor of $\frac{R-1}{R^3}$.
  2. **Local (In-Region) Deadlocks**: Occur when transactions attempt to write to overlapping keys in the same region at almost the same time. Since local lock acquisition does not require cross-region network round-trips to start, they must start within a very small **constant 5ms window**. We estimate that only half of these transactions B will actually acquire the locks in the "wrong" order, by random chance, and thus, a scaling factor of **0.5** applies.
  
  The total expected cycles for an MR-MR pair is the sum of both the wide deadlock contribution and the local deadlock contribution.
* **For SR / Mixed Pairs**:
  If at least one transaction is Single-Region (`SR`), all conflicts are restricted within a single region. Therefore, only the local **5ms window** applies, scaled by a factor of **0.5**.

* **Abort Rule**: Each cycle has a `0.5` chance of aborting the transaction. The deadlock abort probability after $N$ expected cycles is:
  $$P_{\text{deadlock\_abort}} = 1 - 0.5^N$$

### 3.3. HLC Clock Drift Modeling
Hybrid Logical Clocks (HLC) bound node clock offsets in CockroachDB to a maximum uncertainty window ($\epsilon \le 250\text{ms}$). This relative drift (i.e. the total drift between two clocks) (bounded at $2\epsilon = 500\text{ms}$) is modeled as a discrete probability distribution of relative clock error $e \in [-500, 500]\text{ms}$. 

The error patterns can be customized, byt for now we use the following (relative) error distribution:
* **No Drift (0ms)**: $35\%$ probability.
* **Minor Drifts ($\pm 5\text{ms}, \pm 10\text{ms}$)**: $15\%$ probability each.
* **Major Drifts ($\pm 50\text{ms}$)**: $2\%$ probability each.
* **Extreme Drifts ($\pm 100\text{ms}$)**: $0.5\%$ probability each.

When evaluating contention, the blocker transaction's logical timestamp relative to our transaction is shifted by the scenario's HLC clock drift $e$:
$$\text{LogicalTime}_{\text{Blocker}} - \text{LogicalTime}_{\text{Our}} = (\text{StartPhysical}_{\text{Blocker}} - \text{StartPhysical}_{\text{Our}}) + e$$

---

## 4. Final Integration Math

The final success/abort metrics are integrated at constructor-time, for each transaction type $i$:
1. **Success Latencies**: The base networking-only latency is convolved (summed) with the contention-induced success latency distribution by shifting the additional success latencies:
   $$\text{SuccessLatency}_{i} = \text{AdditionalSuccessLatency}_{i} + \text{NetworkingOnlySuccessLatency}_{i}$$
2. **Abort Rates**: Combines read refresh aborts and deadlock aborts:
   $$\text{Rate}_{\text{abort_final}} = \text{Rate}_{\text{Abort_ReadRefresh}} + (1 - \text{Rate}_{\text{Abort_ReadRefresh}}) \times \text{Rate}_{\text{Deadlock}}$$
3. **Abort Latencies**: A unified mixture distribution of `read_refresh_abort_latencies` (scaled by $P_{\text{ReadRefresh}}$) and `deadlock_abort_latencies` (scaled by $(1 - P_{\text{ReadRefresh}}) \times P_{\text{Deadlock}}$), normalized using `DistributionOfLatency::Normalize()` so the conditional abort latency distribution sums to $1.0$.

