# Simulator Architecture Refactoring Plan

> **Revision note.** This is a revised plan. The first version treated the five
> simulators as five equal peers to be refactored one-by-one against a common
> `BaseSimulator`, and folded the convergence constants together as a side effect.
> Measuring the actual code changed three things: (a) the simulators form **two
> families**, not five peers, and nearly all the duplication is *within* families;
> (b) the convergence constants are **not** identical today, so unifying them is a
> semantics change that invalidates already-generated results, not a refactor;
> (c) four of five simulators are **non-deterministic**, so no refactor can
> currently be shown to be behaviour-preserving. The plan below is reordered around
> those findings.

---

## Executive Summary

The codebase contains **5 simulators** for different distributed and single-region
database concurrency control protocols:

1. **2PL Simulator** (`2pl_simulator/`) — Two-Phase Locking with wound-wait/wait-die deadlock avoidance.
2. **CockroachDB Simulator** (`cockroach_simulation/`) — MVCC with write intents, read refresh, deadlock detection.
3. **DSQL Simulator** (`dsql_simulator/`) — Multi-region active-active OCC with adjudicator verification.
4. **Single-Region SSI Simulator** (`singleregion_ssi_simulator/`) — SSI with SIREAD locks and rw-antidependency tracking.
5. **Sunstorm Simulator** (`sunstorm_simulator/`) — Multi-region CC with fast-path local validation and distributed commit ordering.

Together they are ~12,260 lines of C++ (plus ~620 lines of Python plotting).
Maintenance is painful because a fix to the stopping criteria, the trend test, or
the CSV schema has to be applied by hand in up to five places — and, in practice,
often isn't (see §2.3).

The goal of this refactor is to consolidate the shared simulation infrastructure
into a reusable core library (`sim_core/`), **without changing any simulation
result**. Behavioural equivalence is the hard constraint, and §3 establishes the
harness that enforces it before any code is moved.

---

## 1. Measured Duplication: Two Families, Not Five Peers

The five simulators split into two families with fundamentally different
measurement models. Similarity *within* a family is very high; *across* families it
is near zero.

| | **Family A** | **Family B** |
| :--- | :--- | :--- |
| Members | 2PL, Cockroach | DSQL, SSI, Sunstorm |
| Accounting model | `transactions_` list of live txn objects | `attempt_records_` + `initial_txns_` |
| Window boundaries | `GetTCompletedUpTo()` / `GetTResolvedUpTo()` | `GetTimespanStart()` / `GetTimespanEnd()` / `GetUnfinishedAttempt1TimespanEnd()` |
| Per-attempt stats | recorded in `SimulationResult.h` | `AttemptRecord` / `AttemptStat` inline in `*Simulator.h` |
| Result serialization | separate `SimulationResult.h` (~735 lines) | inline in `*Simulator.h` |
| Latency model | computed inside the simulator | separate `*LatencyCalculator.h` (235–277 lines, **has unit tests**) |
| C++ size | ~6,085 lines | ~6,176 lines |

### 1.1. Measured similarity (whitespace- and prefix-normalized diffs)

**Within Family B — extremely high:**

| Comparison | Differing lines | Of |
| :--- | ---: | :--- |
| `main_eval_dsql_batch.cpp` vs `main_eval_ssi_batch.cpp` | **7** | 299 / 298 |
| `main_eval_ssi_batch.cpp` vs `main_eval_sunstorm_batch.cpp` | 46 | 298 / 288 |
| `SSISimulator.h` vs sunstorm `Simulator.h` | 202 | 558 / 598 |
| `DSQLSimulator.h` vs `SSISimulator.h` | 353 | 651 / 558 |

Most of the `*Simulator.h` divergence is the event enum, the CC/Manager class name,
and one constant — not logic.

**Within Family A — high on results, low on the engine:**

| Comparison | Differing lines | Of |
| :--- | ---: | :--- |
| `2pl_simulator/SimulationResult.h` vs `cockroach_simulation/SimulationResult.h` | ~150 | 735 / 733 |
| `main_eval_batch.cpp` vs `main_eval_cockroach_batch.cpp` | 382 | 371 / 277 |

**Across families — effectively unrelated:**

| Comparison | Differing lines | Of |
| :--- | ---: | :--- |
| `main_eval_dsql_batch.cpp` vs `2pl_simulator/main_eval_batch.cpp` | 458 | 299 / 371 |

**Implication.** The win is *concentrated*, not evenly spread. Averaging to
"60–70% duplication across all five" leads to building a cross-family abstraction
that mostly isn't needed. Collapsing Family B (3 → 1) alone removes roughly 2,900
lines and eliminates the highest-similarity clones in the repo.

### 1.2. Component-level duplication

| Component | Where it's duplicated | Notes |
| :--- | :--- | :--- |
| `DataPoint`, `aggregate_into_time_buckets()`, `is_significantly_increasing_time_aware()` | **verbatim copy** in `2pl/SimulationResult.h`, `cockroach/SimulationResult.h`, `DSQLSimulator.h`, `SSISimulator.h`, `sunstorm/Simulator.h` | Identical OLS + *t*-test. Zero-risk extraction. |
| `TxnTableDataAccessPattern.h` | **byte-identical** in 2PL, Cockroach, SSI, Sunstorm (md5 `225d991f…`) | Free win. |
| `Table.h`, `Database.h` | 2PL and Sunstorm **byte-identical**; SSI and Cockroach each differ | Partial merge only. |
| `Key.h` | 2PL (20) vs Sunstorm (38, adds `operator==` + `std::hash`) vs Cockroach (43) vs SSI (40) | Sunstorm/Cockroach are supersets of 2PL. |
| `Transaction.h` | 2PL (46), Cockroach (116), Sunstorm (124), SSI (63), DSQL (46) | Most protocol-entangled type. See §4.3. |
| `Workload.h` | 2PL (310), Cockroach (**484**), DSQL (307), SSI (334), Sunstorm (357) | Cockroach carries `ClockErrorPattern` / `max_clock_offset`. See §4.4. |
| `WorkloadParams` + `IsEqualOrWorse()` monotonic pruning | all 5 `main_eval_*_batch.cpp` | Near-identical within Family B. |
| `LockUtilisationCalculator.h` | 2PL (123) / Cockroach (122) | Not in the original plan. |
| `*LatencyCalculator.h` | DSQL (256) / SSI (277) / Sunstorm (235) | Family-B-specific. Not in the original plan. **Has unit tests** in `tests/performance/`. |
| `plot_*.py` | 6 scripts across 5 dirs, all distinct md5s | ~620 lines. |

---

## 2. Blockers That Must Be Cleared First

### 2.1. Four of five simulators are non-deterministic

| Simulator | Default workload seed |
| :--- | :--- |
| Cockroach | `42` (pinned — `cockroach_simulation/Workload.h:46`, and passed explicitly at `main_eval_cockroach_batch.cpp:260,288`) |
| 2PL | `std::random_device{}()` — `2pl_simulator/Workload.h:204` |
| DSQL | `std::random_device{}()` — `dsql_simulator/DSQLWorkload.h:204` |
| SSI | `std::random_device{}()` — `singleregion_ssi_simulator/Workload.h:218` |
| Sunstorm | `std::random_device{}()` — `sunstorm_simulator/Workload.h:241` |

None of the four pass an explicit seed from their batch mains. Consequently
re-running the same workload produces different CSVs, and the question *"did my
refactor change behaviour?"* is **unanswerable today**. This must be fixed before
any code is moved. It is also independently valuable: thesis results should be
reproducible.

### 2.2. There is effectively no test coverage of the simulators

- `tests/cockroach_simulation/SimulatorTest.cpp` (306 lines) is **untracked in git and
  not wired into `CMakeLists.txt`** — it does not build or run.
- The only simulator-adjacent tests that do run are the Family-B latency calculators
  (`tests/performance/{DSQLLatencyCalculatorTest,SSILatencyCalculatorTest,SunstormLatencyCalculatorTest}.cpp`).
  These are a useful safety net for Phase 3 and should be treated as such.

"Verify with existing tests" is therefore not an available verification strategy.
Golden-output regression (§3) is.

### 2.3. The convergence constants are **not** identical today

| Parameter | 2PL | Cockroach | DSQL | Sunstorm | SSI |
| :--- | :--- | :--- | :--- | :--- | :--- |
| min txns / category, stability window | 5 | **20** | 5 | 5 | 5 |
| min txns / category, saturation window | 25 | 25 | 25 | 25 | 25 |
| saturation abort-rate test | `> 0.99` | **`>= 0.975`** *(with a `TODO(bori00)` to revert)* | `> 0.99` | `> 0.99` | `> 0.99` |
| max simulation time | 1,000,000 ms cutoff | 1,000,000 ms cutoff | 50,000 ms | 50,000 ms | **80,000 ms** |
| stability interval | `max(100/tps·1000, 5000)` | `max(100/tps·1000, 5000)` | — | — | — |
| check cadence | `stability/5` | `stability/5` | — | — | — |

Two traps here:

1. **The original plan's §5 claim** that the refactor "guarantees identical stopping
   criteria, saturation thresholds and statistical rigor across all 5 evaluations"
   describes a *semantics change*, not a refactor. Applied silently, it changes
   every number already produced (see the ~30 result CSVs in the working tree) and
   makes them incomparable with post-refactor runs.
2. **Dead divergence.** `check_abort_rate_saturation_ms` is initialized to `1000.0`
   in 2PL (`Simulator.h:69`) and `5000.0` in Cockroach (`Simulator.h:85`), but *both
   constructors unconditionally overwrite it* with `stability_interval_ms / 5.0`
   (`2pl_simulator/Simulator.h:78`, `cockroach_simulation/Simulator.cpp:17`). A naive
   merge that "picks one" of the initializers would silently change behaviour in a
   way that is invisible on inspection.

**Decision:** the shared `ConvergenceConfig` ships the *current per-simulator values
as named presets*, so the refactor is a provable no-op. Harmonizing them is
**Phase 7** — a separate, deliberate change with a full re-run and a note in the
thesis.

### 2.4. Existing partial work

`simulator/` already exists at the repo root containing empty `utils/` and
`workload/` subdirectories — a stalled earlier attempt. It should be removed or
adopted deliberately. A top-level directory named `simulator/` sitting next to five
directories named `*_simulator/` is also confusing; this plan uses **`sim_core/`**
(alternatively `src/sim_core/`, matching the existing `src/`).

---

## 3. Phase 0 — Determinism and the Golden-Output Harness (blocking)

**Risk: minimal. Effort: ~half a day. Nothing else starts until this is done.**

1. **Pin seeds.** Replace `std::random_device{}()` defaults with an explicit
   constant in all four affected `Workload` classes, and thread a `--seed` flag
   through all five `main_eval_*_batch.cpp` entrypoints (default `42`, matching
   Cockroach).
2. **Confirm determinism.** Run each simulator twice on the same workload; the CSVs
   must be byte-identical. Investigate any residual non-determinism (unordered
   container iteration order is the likely culprit — note `std::unordered_map` use in
   the bucketing code and `std::hash<Key>` specializations).
3. **Freeze golden output.** Pick ~8–10 representative workloads per simulator —
   spanning converged, saturated, and cutoff outcomes, and both low and high TPS —
   and store their `abort_results.csv`, `status_results.csv`, `latency_results.csv`
   and `plot_data.csv` under `tests/golden/<simulator>/`.
4. **Add the regression script.** `tests/run_golden_regression.sh` re-runs the frozen
   set and `diff`s against the stored output. **Byte-identical is the pass
   criterion** for Phases 1–6.

Without this, Phases 3–5 of the original plan are not "Risk: Medium" — they are
unbounded risk, because there is no way to detect a regression.

---

## 4. Target Architecture

```
sim_core/
├── utils/
│   ├── DataPoint.h              # DataPoint struct
│   ├── TrendAnalysis.h/.cpp     # aggregate_into_time_buckets(), is_significantly_increasing_time_aware()
│   ├── Statistics.h/.cpp        # linear-interpolated percentiles (P25..P100), mean
│   └── SimulationStatus.h       # CONVERGED / ABORT_SATURATED / NOT_CONVERGED + stringifiers
│
├── workload/
│   ├── DataAccessPattern.h      # byte-identical across 4 simulators today
│   ├── Key.h / Table.h / Database.h
│   ├── WorkloadCore.h/.cpp      # common JSON schema, category sampling, arrival intervals, RNG
│   └── TxnLifecycle.h           # attempt log / timestamps, embedded by composition (see §4.3)
│
├── convergence/
│   ├── ConvergenceConfig.h      # per-simulator PRESETS (see §2.3) — not a single set of values
│   └── ConvergenceDriver.h/.cpp # saturation check, stability trend check, window adjustment, check cadence
│
├── result/
│   ├── AttemptRecorder.h/.cpp   # AttemptRecord / AttemptStat, abort-rate-by-attempt
│   └── SimulationResult.h/.cpp  # bucketing, percentiles, CSV export
│
├── batch/
│   ├── WorkloadParams.h         # filename/JSON parameter extraction
│   ├── BatchPruner.h/.cpp       # IsEqualOrWorse() monotonic pruning
│   └── BatchRunner.h/.cpp       # directory traversal, resume, CSV writers, plot invocation
│
└── scripts/
    └── plot_simulation.py       # one parameterized plotting script
```

### 4.1. No `BaseSimulator` — extract the policy, not the loop

The original plan proposed `BaseSimulator<TEvent, TEventType>` owning the event
queue and the clock. **This is dropped.** The event loops differ in ways a base
class cannot absorb cheaply:

- 2PL uses `EventPriorityCompare` ordering on timestamp only (`2pl_simulator/Simulator.h:41`).
- Cockroach's `Event::operator>` adds a `random_priority` tie-break for
  deterministic-but-shuffled ordering (`cockroach_simulation/Simulator.h:41-45`).
- Sunstorm's events carry a `region_id` field.
- Each has a distinct event enum and distinct arrival/retry semantics.

A shared base buys ~40 lines of priority-queue boilerplate and costs a virtual
dispatch per event plus type gymnastics in every protocol.

What *is* worth extracting is the **stopping-criteria driver**: the
`next_check_time_ms` cadence, the saturation-then-stability ordering, the cutoff
handling, and the window adjustment. That becomes `ConvergenceDriver`, which each
simulator **calls** once per check tick while continuing to own its own queue and
clock.

### 4.2. `ConvergenceDriver` responsibilities

1. **Saturation check** — 1st-attempt abort rates over the saturation window;
   per-category window expansion when below `min_txns_saturation`; signal
   `ABORT_SATURATED` above the configured threshold.
2. **Stability / trend check** — collect per-category latency and abort-rate points
   in `[T_end - W, T_end]`, expand the window backwards per category when under
   `min_txns_stability`, bucket, then run
   `is_significantly_increasing_time_aware()`; signal `CONVERGED` when no category
   trends upward.
3. **Window boundary helpers** — `GetAdjustedTStartForMinTxnCount()` and friends.

Config is supplied by the caller as a preset:

```cpp
struct ConvergenceConfig {
    double bucket_size_ms;
    double stability_interval_ms;        // base value; scaled by max(100/tps*1000, base)
    double check_interim_divisor;        // = 5.0 for family A
    double saturation_abort_rate_threshold;
    bool   saturation_threshold_inclusive;  // 2PL: '>' ; Cockroach: '>=' — see §2.3
    size_t min_txns_per_category_stability;
    size_t min_txns_per_category_saturation;
    double max_simulation_time_ms;
};

namespace presets {
    ConvergenceConfig TwoPL();      // 5,  > 0.99,  cutoff 1e6
    ConvergenceConfig Cockroach();  // 20, >= 0.975, cutoff 1e6
    ConvergenceConfig FamilyB();    // 5,  > 0.99,  50,000 ms
    ConvergenceConfig SSI();        // FamilyB() with max_simulation_time_ms = 80,000
}
```

The presets exist so Phases 1–6 are provably behaviour-preserving. Phase 7 collapses
them.

### 4.3. Transaction: composition, not inheritance

The original plan proposed `BaseTransaction` with protocol-specific subclasses. That
forces shared `SimulationResult` / recorder code to operate on `BaseTransaction*` and
downcast in every protocol — usually worse than the duplication it removes.

Use **composition** instead: a `TxnLifecycle` struct (txn id, category index,
original start timestamp, per-attempt start/end timestamps, attempt count, aborted
flag) embedded as a member of each protocol's own transaction type. Shared machinery
consumes `const TxnLifecycle&`.

One semantic divergence must be named explicitly rather than papered over: Cockroach's
`SimulationResult` measures latency from `original_start_timestamp` (retry-inclusive)
while 2PL measures from `start_timestamp` (per-attempt). `TxnLifecycle` carries both
and the recorder takes an explicit policy flag.

### 4.4. Workload: shared core + protocol extension

Cockroach's `Workload.h` is 484 lines against 307–357 elsewhere because it carries
`ClockErrorPattern` and `max_clock_offset`. A single canonical `Workload` becomes
either a god-object or a lossy merge.

Instead: `WorkloadCore` holds the fields all five share (database, categories, tps,
wrtt, seed, name, restart_aborted, min_duration) and parses the common JSON schema;
each protocol adds an extension struct parsed from the same file.

**Prerequisite:** verify that all five actually read the same JSON schema. The
original plan asserted backward compatibility without checking. Diff a
representative workload JSON against each of the five parsers before Phase 5.

---

## 5. Implementation Roadmap

```mermaid
flowchart TD
    P0["Phase 0: Determinism + Golden Harness<br/>(BLOCKING)"] --> P1["Phase 1: Trend math & Statistics"]
    P0 --> P2["Phase 2: Unified plot script"]
    P1 --> P3["Phase 3: Collapse DSQL+SSI+Sunstorm into one simulator<br/>(THE BIG WIN)"]
    P1 --> P4["Phase 4: Shared SimulationResult for 2PL+Cockroach"]
    P3 --> P5["Phase 5: ConvergenceDriver with per-sim presets"]
    P4 --> P5
    P5 --> P6["Phase 6: Shared batch runner"]
    P6 --> P7["Phase 7 (SEPARATE DECISION):<br/>Harmonize constants + full re-run"]
```

Phases 3 and 4 are independent and may proceed in parallel.
**CMake changes belong to each phase, not to a trailing cleanup phase.**

### Phase 1 — Trend math & statistics (Risk: minimal)

The trend functions are verbatim clones in five files; extraction cannot change
behaviour if done literally.

1. Create `sim_core/utils/{DataPoint.h,TrendAnalysis.h/.cpp,Statistics.h/.cpp,SimulationStatus.h}`.
2. Add unit tests in `tests/sim_core/TrendAnalysisTest.cpp`: OLS slope, residual
   standard error, the `df > 10 ? 1.73 : 2.0` critical-value branch, the `n < 3`,
   `den == 0`, `beta1 <= 0` and `se_beta1 == 0` edge cases, and bucketing against
   hand-computed vectors.
3. Replace the five copies with includes. **Wire the new tests into `CMakeLists.txt`.**
4. Gate: golden regression byte-identical.

Also free in this phase: promote the byte-identical `TxnTableDataAccessPattern.h`
to `sim_core/workload/DataAccessPattern.h` (4 simulators), and the byte-identical
2PL/Sunstorm `Table.h` + `Database.h`.

### Phase 2 — Unified plot script (Risk: minimal, no C++ involved)

Merge the six `plot_*.py` scripts into `sim_core/scripts/plot_simulation.py`,
parameterized by input CSV, output PNG, workload name and protocol title. Subplots:
bucketed average latency with trend line; bucketed 1st-attempt abort rate with trend
line and convergence-window shading; optional throughput vs arrival rate.

Verify by regenerating the plots for the golden workloads and comparing visually —
plots are not part of the byte-identical gate.

### Phase 3 — Collapse Family B: DSQL + SSI + Sunstorm → one simulator (Risk: medium; highest value)

This is where the maintenance pain actually lives (7 differing lines out of 299
between two of the batch mains).

1. Define the seams. The three differ in exactly three places:
   - the event enum and its handler switch,
   - the concurrency-control class (`AdjudicatorSystem` 88 / `SSIManager` 133 / `ConcurrencyController` 313),
   - the latency calculator (`DSQLLatencyCalculator` 256 / `SSILatencyCalculator` 277 / `SunstormLatencyCalculator` 235).
2. Introduce `SimulatorB<EventType, ConcurrencyController, LatencyCalculator>` in
   `sim_core/` carrying the shared ~450 lines of attempt recording, timespan
   bookkeeping, convergence checking and CSV export.
3. Migrate **SSI first** (smallest CC), then Sunstorm, then DSQL. Golden regression
   after each.
4. The existing `tests/performance/*LatencyCalculatorTest.cpp` suites are the safety
   net for the latency-calculator seam — keep them green throughout.
5. Note the one genuine constant divergence: SSI's `kMaxSimulationTimeMs = 80000`
   vs 50000 for the other two. Preserve it via the preset (§4.2), do not merge it.

Expected reduction: ~2,900 lines.

### Phase 4 — Shared `SimulationResult` for Family A (Risk: low)

`2pl_simulator/SimulationResult.h` and `cockroach_simulation/SimulationResult.h` are
~90% identical (150 differing lines of ~735). Cockroach's is a superset: it adds
`t_completed_up_to` / `t_resolved_up_to` / `total_aborts_count` /
`deadlock_aborts_count`, two extra CSV columns, and reads
`original_start_timestamp` instead of `start_timestamp`.

1. Promote Cockroach's version to `sim_core/result/SimulationResult.h`, with the
   extra fields optional and the timestamp source selected by an explicit policy flag
   (§4.3).
2. **Guard the CSV schema.** 2PL's `plot_data.csv` header must keep exactly its
   current columns, or the golden diff will fail and downstream plots will break.
3. Also merge `LockUtilisationCalculator.h` (2PL 123 / Cockroach 122) here.
4. Gate: golden regression byte-identical.

### Phase 5 — `ConvergenceDriver` with per-simulator presets (Risk: low by construction)

1. Create `sim_core/convergence/{ConvergenceConfig.h,ConvergenceDriver.h/.cpp}`.
2. Populate the presets from the table in §2.3 — **including** Cockroach's `0.975`
   and its `>=` comparison, and its `min_txns_stability = 20`.
3. Replace the per-simulator convergence code with calls into the driver. The
   simulators keep owning their event queues and clocks (§4.1).
4. Add unit tests over synthetic series: steady, increasing, saturated, too-few-samples.
5. Gate: golden regression byte-identical. Any diff here is a bug in the preset, not
   an acceptable change.

### Phase 6 — Shared batch runner (Risk: low)

1. Extract `WorkloadParams`, `IsEqualOrWorse()`, directory traversal, resume-skip
   logic, and the CSV writers into `sim_core/batch/`.
2. Do **Family B first** — those three mains are nearly identical, so this is close
   to a delete. Family A separately; 2PL and Cockroach's mains share far less (382
   differing lines).
3. Reduce each `main_eval_*_batch.cpp` to a thin entrypoint supplying a simulator
   factory, a convergence preset, and any protocol-specific CSV columns.
4. Restructure `CMakeLists.txt`: today every header is listed explicitly per target
   (lines 133–229), which does not scale. Use an `INTERFACE` library for the
   header-only parts of `sim_core` plus a small compiled library for the `.cpp` files,
   and link it into each executable and test target.
5. Gate: golden regression byte-identical.

### Phase 7 — Harmonize convergence constants (SEPARATE DECISION, not a refactor)

Only after Phases 0–6 are green. This step **will change results** and must be
treated as an experimental-methodology change:

1. Decide the canonical values — in particular whether Cockroach reverts to
   `> 0.99` (per its existing `TODO(bori00)`) and whether `min_txns_stability`
   converges on 5 or 20.
2. Re-run the **full** evaluation suite for all five simulators.
3. Regenerate the golden set at the new values.
4. Record the change and its rationale in the thesis; do not mix pre- and
   post-harmonization numbers in the same comparison.

---

## 6. Expected Outcome

* **Code reduction:** ~2,900 lines from Phase 3, ~600 from Phase 4, ~400 from
  Phase 5, ~700 from Phase 6, ~450 from Phase 2 — roughly **5,000 lines**, most of it
  concentrated in Family B.
* **Reproducibility:** pinned seeds and a golden-output harness, valuable for the
  thesis independently of the refactor.
* **Bug-fix propagation:** a correction to the trend test, window expansion, or CSV
  schema lands once.
* **Honest consistency:** stopping criteria become *explicitly* configured per
  simulator rather than accidentally divergent — and any decision to unify them is
  visible, dated, and accompanied by a re-run.
* **Extensibility:** a sixth protocol in Family B needs only a CC class, a latency
  calculator, and an event enum.

## 7. Explicit Non-Goals

* **No `BaseSimulator` owning the event loop** (§4.1).
* **No `BaseTransaction` inheritance hierarchy** (§4.3).
* **No single canonical `Workload` class** (§4.4).
* **No cross-family unification of the simulator engine.** Families A and B use
  different measurement models; forcing them together is not obviously a win and is
  deliberately deferred until after Phases 3 and 4 make the remaining overlap visible.
* **No silent change to any simulation result** before Phase 7.
