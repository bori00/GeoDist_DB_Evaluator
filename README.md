# GeoDist_DB_Evaluator

Tools for evaluating geo-distributed databases (Spanner, CockroachDB, Aurora DSQL, Sunstorm, single-region SSI) under multi-region workloads. Each database's transaction protocol is modelled in two complementary ways.

**Analytical model** (`analytical/`). Closed-form estimates computed directly from a workload description and an environment (inter-region round-trip times, clock error). On the performance side, each database has an estimator that composes the protocol's phases into a latency distribution and an abort probability per transaction category, using a contention model (expected concurrent transactions, conflict probability over hot/cold keys). On the reliability side, it computes availability and durability from node failure and repair rates under different replica placement strategies. Results are instant but rest on simplifying assumptions, e.g. independence between conflicts.

**Simulators** (`simulations/`). Discrete-event simulations of each database's concurrency control: transactions arrive at a target throughput, access concrete keys, and acquire locks, validate, wait, wound or abort as the real protocol would, with per-node clocks where the protocol depends on time (TrueTime commit-wait, Cockroach uncertainty intervals, DSQL timestamps). A run continues until latency and abort rate stabilise, or until it is clear the database cannot sustain the requested throughput, and reports measured latency, abort rates and a terminal status. Simulations capture effects the analytical model approximates away (queueing behind locks, wait chains, retries), at the cost of runtime.

Both approaches use the same workload vocabulary (transaction categories, hot/cold key access, read/write sets, regions), so their results can be compared directly.

## Layout

| Path | Contents |
|---|---|
| `analytical/src/reliability/` | Analytical availability and durability model (MTTR / success probability per placement strategy). Entry point: `reliability_main.cpp` (`comparison_tool`). |
| `analytical/src/performance/` | Analytical latency and abort-rate estimators, one per database (`latency_and_abort/`), plus workload config, contention model and CSV I/O. Entry points: `latency_main.cpp` (`latency_benchmark`), `latency_phases_main.cpp` (`latency_phases_main`). |
| `simulations/core/` | Shared simulator core: clocks, workload generation, convergence detection, statistics, batch runner, plotting scripts. |
| `simulations/2pl/` | Spanner simulator (2PL, wound-wait, TrueTime commit-wait). Binary: `2pl_eval_batch`. |
| `simulations/cockroach/` | CockroachDB simulator. Binary: `cockroach_eval_batch`. |
| `simulations/dsql/` | Aurora DSQL simulator (OCC with adjudicators). Binary: `dsql_eval_batch`. |
| `simulations/ssi/` | Single-region SSI simulator. Binary: `ssi_eval_batch`. |
| `simulations/sunstorm/` | Sunstorm simulator. Binary: `sunstorm_eval_batch`. |
| `simulations/<db>/HOT_COLD_*` | Per-evaluation workload sets and their result CSVs. |
| `workloads/` | Workload definitions for the analytical model, and the generators for the simulator workload sets. |
| `tests/` | GoogleTest suites: `reliability/` and `performance/` test the analytical model; `sim_core/` and `simulators/` test the simulators. |
| `simulation_evals.sh` | Builds the simulator binaries and runs the evaluation suite (`--help` for options). |
| `eval_sets/` | Extra evaluation sweeps, sourced by `simulation_evals.sh`. |
| `average_runs_across_seeds.py` | Averages simulation results over several seeds. |

## Building

```
cmake -S . -B <build-dir> -DCMAKE_BUILD_TYPE=Release
cmake --build <build-dir> --target <target>
```

Requires a C++20 compiler, Boost and jsoncpp; GoogleTest is fetched by CMake.
