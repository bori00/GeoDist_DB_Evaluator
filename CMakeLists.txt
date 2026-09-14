cmake_minimum_required(VERSION 3.14)
project(GeoDist_DB_Evaluator)

set(CMAKE_CXX_STANDARD 20)

find_package(PkgConfig REQUIRED)
find_package(Boost REQUIRED)
pkg_check_modules(JSONCPP REQUIRED IMPORTED_TARGET jsoncpp)

# Add include directories for the new structure
include_directories(
    .
    src/reliability/config
    src/reliability/mttr_success_prob
    src/reliability/api
    src/performance
    src/performance/workload/config
    src/performance/workload/contention
    src/performance/latency_and_abort
    src/performance/io
)

# Shared simulator core (sim_core). Header-only: no compiled sources, so an
# INTERFACE library is enough.
add_library(sim_core INTERFACE)
target_include_directories(sim_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_sources(sim_core INTERFACE
        simulations/core/utils/DataPoint.h
        simulations/core/utils/TrendAnalysis.h
        simulations/core/utils/Statistics.h
        simulations/core/utils/SimulationStatus.h
        simulations/core/utils/PlotScript.h
        simulations/core/result/SimulationResult.h
        simulations/core/core/FamilyBSimulatorBase.h
        simulations/core/batch/BatchCommon.h
        simulations/core/batch/FamilyBBatchRunner.h
        simulations/core/batch/FamilyABatchRunner.h
        simulations/core/convergence/ConvergenceDriver.h
        simulations/core/latency/LatencyCalculator.h
        simulations/core/lock/LockUtilisationCalculator.h
        simulations/core/lock/WaitingQueueStats.h
        simulations/core/workload/TxnTableDataAccessPattern.h
        simulations/core/workload/Key.h
        simulations/core/workload/Table.h
        simulations/core/workload/Database.h
        simulations/core/workload/KeyGenerator.h
        simulations/core/workload/ValueAndProb.h
        simulations/core/workload/HomeRegion.h
        simulations/core/clocks/functions/MarginalDistribution.h
        simulations/core/clocks/functions/OrnsteinUhlenbeck.h
        simulations/core/clocks/functions/Sawtooth.h
        simulations/core/clocks/functions/TimeFunction.h
        simulations/core/clocks/ClockFunction.h
        simulations/core/clocks/ClockSampleTrace.h
        simulations/core/clocks/Environment.h
        simulations/core/clocks/SyncedClock.h)

# ValueAndProb.h parses workload JSON, so sim_core consumers need jsoncpp.
target_link_libraries(sim_core INTERFACE PkgConfig::JSONCPP)

# Create a library for the reliability logic
add_library(reliability
        src/reliability/config/PlacementStrategy.h
        src/reliability/config/DataUsage.h
        src/reliability/config/Environment.h
        src/reliability/mttr_success_prob/AbstractMTTRSuccessProbEvaluator.h
        src/reliability/mttr_success_prob/IndepNodesRandomPlacementMTTRSuccessProbEvaluator.cpp
        src/reliability/mttr_success_prob/IndepNodesRandomPlacementMTTRSuccessProbEvaluator.h
        src/reliability/mttr_success_prob/DepNodesRandomPlacementMTTRSuccessProbEvaluator.cpp
        src/reliability/mttr_success_prob/DepNodesRandomPlacementMTTRSuccessProbEvaluator.h
        src/reliability/mttr_success_prob/DepNodesSingleRegionPlacementMTTRSuccessProbEvaluator.cpp
        src/reliability/mttr_success_prob/DepNodesSingleRegionPlacementMTTRSuccessProbEvaluator.h
        src/reliability/mttr_success_prob/DepNodesMultiRegionPlacementMTTRSuccessProbEvaluator.cpp
        src/reliability/mttr_success_prob/DepNodesMultiRegionPlacementMTTRSuccessProbEvaluator.h
        src/reliability/mttr_success_prob/MTTRSuccessProbEvaluatorFactory.cpp
        src/reliability/mttr_success_prob/MTTRSuccessProbEvaluatorFactory.h
        src/reliability/api/AvailabilityCalculator.cpp
        src/reliability/api/AvailabilityCalculator.h
        src/reliability/api/DurabilityCalculator.cpp
        src/reliability/api/DurabilityCalculator.h
)

# Create a library for the performance logic
add_library(performance
        src/performance/workload/config/DBSize.h
        src/performance/workload/config/TxnDataAccessPattern.h
        src/performance/workload/config/TxnGeoCategory.h
        src/performance/workload/config/TxnRegionalDataAccessPattern.h
        src/performance/workload/config/TxnType.h
        src/performance/workload/contention/ConflictProbEvaluator.h
        src/performance/workload/contention/ConflictProbEvaluator.cpp
        src/performance/workload/contention/RegionalConflictProbEvaluator.cpp
        src/performance/workload/contention/RegionalConflictProbEvaluator.h
        src/performance/workload/contention/contention_utils.cpp
        src/performance/workload/contention/contention_utils.h
        src/performance/workload/contention/ConcurrentTransactionCountEstimator.cpp
        src/performance/workload/contention/ConcurrentTransactionCountEstimator.h
        src/performance/workload/config/Workload.h
        src/performance/io/WorkloadJsonReader.cpp
        src/performance/io/WorkloadJsonReader.h
        src/performance/latency_and_abort/ValueAndProb.h
        src/performance/latency_and_abort/AbortRate.h
        src/performance/latency_and_abort/LatencyAndAbortEstimator.cpp
        src/performance/latency_and_abort/LatencyAndAbortEstimator.h
        src/performance/latency_and_abort/DSQLLatencyAndAbortEstimator.cpp
        src/performance/latency_and_abort/DSQLLatencyAndAbortEstimator.h
        src/performance/latency_and_abort/DSQLLatencyAndAbortEstimator.h
        src/performance/latency_and_abort/DSQLLatencyAndAbortEstimator.cpp
        src/performance/latency_and_abort/SpannerNetworkingOnlyLatencyAndAbortEstimator.cpp
        src/performance/latency_and_abort/SpannerNetworkingOnlyLatencyAndAbortEstimator.h
        src/performance/latency_and_abort/SpannerWithCCLatencyAndAbortEstimator.cpp
        src/performance/latency_and_abort/SpannerWithCCLatencyAndAbortEstimator.h
        src/performance/latency_and_abort/latency_utils.cpp
        src/performance/latency_and_abort/latency_utils.h
        src/performance/latency_and_abort/math_utils.cpp
        src/performance/latency_and_abort/math_utils.h
        src/performance/LatencyBenchmark.cpp
        src/performance/LatencyBenchmark.h
        src/performance/io/BenchmarkCsvWriter.cpp
        src/performance/io/BenchmarkCsvWriter.h
        src/performance/io/BenchmarkConfig.cpp
        src/performance/io/BenchmarkConfig.h
        src/performance/workload/config/Environment.h
        src/performance/latency_and_abort/SingleRegionAuroraDBLatencyAndAbortEstimator.cpp
        src/performance/latency_and_abort/SingleRegionAuroraDBLatencyAndAbortEstimator.h
        src/performance/latency_and_abort/SunstormLatencyAndAbortEstimator.cpp
        src/performance/latency_and_abort/SunstormLatencyAndAbortEstimator.h
        src/performance/latency_and_abort/CockroachNetworkingOnlyLatencyAndAbortEstimator.cpp
        src/performance/latency_and_abort/CockroachNetworkingOnlyLatencyAndAbortEstimator.h
        src/performance/latency_and_abort/CockroachWithCCLatencyAndAbortEstimator.cpp
        src/performance/latency_and_abort/CockroachWithCCLatencyAndAbortEstimator.h
        src/performance/latency_and_abort/SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator.cpp
        src/performance/latency_and_abort/SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator.h
        src/performance/latency_and_abort/SingleRegionSpannerLatencyAndAbortEstimator.cpp
        src/performance/latency_and_abort/SingleRegionSpannerLatencyAndAbortEstimator.h
)

target_compile_definitions(reliability PRIVATE BOOST_MATH_OVERFLOW_ERROR_POLICY=throw_on_error)
target_compile_definitions(performance PRIVATE BOOST_MATH_OVERFLOW_ERROR_POLICY=throw_on_error)

target_link_libraries(performance PUBLIC PkgConfig::JSONCPP)

target_link_libraries(reliability PRIVATE Boost::boost)

add_executable(GeoDist_DB_Evaluator compute_avail_main.cpp)

configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/environment_constants.json
        ${CMAKE_CURRENT_BINARY_DIR}/environment_constants.json
        COPYONLY
)

target_link_libraries(GeoDist_DB_Evaluator PRIVATE reliability performance PkgConfig::JSONCPP Boost::boost)

add_executable(comparison_tool src/reliability/reliability_main.cpp
        src/performance/latency_and_abort/LatencyAndAbortEstimator.h
        src/performance/workload/config/Environment.h)

target_link_libraries(comparison_tool PRIVATE reliability Boost::boost)

add_executable(latency_benchmark src/performance/latency_main.cpp
        src/performance/latency_and_abort/SunstormLatencyAndAbortEstimator.cpp
        src/performance/latency_and_abort/SunstormLatencyAndAbortEstimator.h
        src/performance/latency_and_abort/SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator.cpp
        src/performance/latency_and_abort/SingleRegionAuroraDBWithInternalRetryLatencyAndAbortEstimator.h)
target_link_libraries(latency_benchmark PRIVATE reliability performance PkgConfig::JSONCPP Boost::boost)

add_executable(latency_phases_main src/performance/latency_phases_main.cpp)
target_link_libraries(latency_phases_main PRIVATE reliability performance PkgConfig::JSONCPP Boost::boost)

add_executable(2pl_eval_batch
        simulations/2pl/main_eval_batch.cpp
        simulations/2pl/TxnCategory.h
        simulations/2pl/LockingSystem.h
        simulations/2pl/LocksOfKey.h
        simulations/2pl/Transaction.h
        simulations/2pl/Workload.h
        simulations/2pl/Simulator.h
        simulations/2pl/SimulationResult.h
        simulations/2pl/LockUtilisationCalculator.h)

target_link_libraries(2pl_eval_batch PRIVATE sim_core PkgConfig::JSONCPP)

add_executable(dsql_eval_batch
        simulations/dsql/main_eval_dsql_batch.cpp
        simulations/dsql/TxnCategory.h
        simulations/dsql/Transaction.h
        simulations/dsql/Workload.h
        simulations/dsql/AccessDataOfKey.h
        simulations/dsql/AdjudicatorSystem.h
        simulations/dsql/SimulationResult.h
        simulations/dsql/Simulator.h)

target_link_libraries(dsql_eval_batch PRIVATE sim_core PkgConfig::JSONCPP)

add_executable(ssi_eval_batch
        simulations/ssi/main_eval_ssi_batch.cpp
        simulations/ssi/TxnCategory.h
        simulations/ssi/Database.h
        simulations/ssi/SSIManager.h
        simulations/ssi/LockData.h
        simulations/ssi/Transaction.h
        simulations/ssi/Workload.h
        simulations/ssi/LatencyCalculator.h
        simulations/ssi/Simulator.h)

target_link_libraries(ssi_eval_batch PRIVATE sim_core PkgConfig::JSONCPP)

add_executable(sunstorm_eval_batch
        simulations/sunstorm/main_eval_sunstorm_batch.cpp
        simulations/sunstorm/TxnCategory.h
        simulations/sunstorm/ConcurrencyController.h
        simulations/sunstorm/Transaction.h
        simulations/sunstorm/Workload.h
        simulations/sunstorm/LatencyCalculator.h
        simulations/sunstorm/Simulator.h)

target_link_libraries(sunstorm_eval_batch PRIVATE sim_core PkgConfig::JSONCPP)

add_executable(cockroach_eval_batch
        simulations/cockroach/main_eval_cockroach_batch.cpp
        simulations/cockroach/ConcurrencyController.cpp
        simulations/cockroach/DeadlockDetector.cpp
        simulations/cockroach/Simulator.cpp
        simulations/cockroach/TxnCategory.h
        simulations/cockroach/Transaction.h
        simulations/cockroach/Workload.h
        simulations/cockroach/ConcurrencyController.h
        simulations/cockroach/DeadlockDetector.h
        simulations/cockroach/Simulator.h
        simulations/cockroach/SimulationResult.h
        simulations/cockroach/LockUtilisationCalculator.h)

target_link_libraries(cockroach_eval_batch PRIVATE sim_core PkgConfig::JSONCPP)

# Google Test Integration
include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/heads/main.zip
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
# For Windows: prevent overriding the parent project's compiler/linker settings
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

enable_testing()

add_executable(reliability_tests
        tests/reliability/IndepNodesMTTRSuccessProbEvaluatorTest.cpp
        tests/reliability/DepNodesMTTRSuccessProbEvaluatorTest.cpp
        tests/reliability/DepNodesSingleRegionPlacementMTTRSuccessProbEvaluatorTest.cpp
        tests/reliability/DepNodesMultiRegionPlacementMTTRSuccessProbEvaluatorTest.cpp
        tests/reliability/MTTRSuccessProbEvaluatorFactoryTest.cpp
        tests/reliability/AvailabilityCalculatorTest.cpp
        tests/reliability/DurabilityCalculatorTest.cpp
        tests/performance/AbortRateTest.cpp
        tests/performance/ConflictProbEvaluatorTest.cpp
        tests/performance/RegionalConflictProbEvaluatorTest.cpp
        tests/performance/ConcurrentTransactionCountEstimatorTest.cpp
        tests/performance/DistributionOfLatencyTest.cpp
        tests/performance/DSQLLatencyAndAbortEstimatorTest.cpp
        tests/performance/SingleRegionAuroraDBLatencyAndAbortEstimatorTest.cpp
        tests/performance/SpannerNetworkingOnlyLatencyAndAbortEstimatorTest.cpp
        tests/performance/SpannerWithCCLatencyAndAbortEstimatorTest.cpp
        tests/performance/latency_utils_test.cpp
        tests/performance/WorkloadJsonReaderTest.cpp
        tests/performance/LatencyBenchmarkTest.cpp
        tests/performance/SunstormLatencyAndAbortEstimatorTest.cpp
        tests/performance/CockroachNetworkingOnlyLatencyAndAbortEstimatorTest.cpp
        tests/performance/CockroachWithCCLatencyAndAbortEstimatorTest.cpp
        tests/performance/SingleRegionSpannerLatencyAndAbortEstimatorTest.cpp)

target_link_libraries(reliability_tests
        reliability
        performance
        sim_core
        GTest::gtest_main)

# Simulator tests (tests/simulators/). These exercise simulations/, never src/ --
# the analytical-model tests live in tests/performance/ and stay in reliability_tests.
#
# One executable per simulator family, and that split is load-bearing: each family
# declares its own global-namespace TxnCategory, Workload, Transaction, Simulator and
# LatencyCalculator with a different layout. Linking two families into one binary is
# an ODR violation -- the linker keeps a single definition of the templates
# instantiated over them, so the wrong copy constructor runs and the tests die on
# bad_alloc / SIGSEGV. Do not merge these targets until the families are namespaced.
add_executable(ssi_sim_tests
        tests/simulators/SSILatencyCalculatorTest.cpp
        simulations/ssi/TxnCategory.h
        simulations/ssi/Database.h
        simulations/ssi/SSIManager.h
        simulations/ssi/LockData.h
        simulations/ssi/Transaction.h
        simulations/ssi/Workload.h
        simulations/ssi/LatencyCalculator.h
        simulations/ssi/Simulator.h)

target_link_libraries(ssi_sim_tests
        sim_core
        PkgConfig::JSONCPP
        GTest::gtest_main)

add_executable(2pl_sim_tests
        tests/simulators/SpannerWorkloadTest.cpp
        simulations/2pl/TxnCategory.h
        simulations/2pl/LockingSystem.h
        simulations/2pl/LocksOfKey.h
        simulations/2pl/Transaction.h
        simulations/2pl/Workload.h
        simulations/2pl/Simulator.h
        simulations/2pl/SimulationResult.h
        simulations/2pl/LockUtilisationCalculator.h)

target_link_libraries(2pl_sim_tests
        sim_core
        PkgConfig::JSONCPP
        GTest::gtest_main)

add_executable(cockroach_sim_tests
        tests/simulators/CockroachWorkloadTest.cpp
        tests/simulators/CockroachConcurrencyControllerTest.cpp
        simulations/cockroach/DeadlockDetector.cpp
        simulations/cockroach/ConcurrencyController.cpp
        simulations/cockroach/Simulator.cpp
        simulations/cockroach/TxnCategory.h
        simulations/cockroach/Transaction.h
        simulations/cockroach/Workload.h)

target_link_libraries(cockroach_sim_tests
        sim_core
        PkgConfig::JSONCPP
        GTest::gtest_main)

add_executable(dsql_sim_tests
        tests/simulators/DSQLSimulatorTest.cpp
        tests/simulators/DSQLWorkloadClockTest.cpp
        simulations/dsql/TxnCategory.h
        simulations/dsql/Transaction.h
        simulations/dsql/Workload.h
        simulations/dsql/AccessDataOfKey.h
        simulations/dsql/AdjudicatorSystem.h
        simulations/dsql/SimulationResult.h
        simulations/dsql/Simulator.h)

target_link_libraries(dsql_sim_tests
        sim_core
        PkgConfig::JSONCPP
        GTest::gtest_main)

add_executable(sunstorm_sim_tests
        tests/simulators/SunstormLatencyCalculatorTest.cpp
        simulations/sunstorm/TxnCategory.h
        simulations/sunstorm/ConcurrencyController.h
        simulations/sunstorm/Transaction.h
        simulations/sunstorm/Workload.h
        simulations/sunstorm/LatencyCalculator.h
        simulations/sunstorm/Simulator.h)

target_link_libraries(sunstorm_sim_tests
        sim_core
        PkgConfig::JSONCPP
        GTest::gtest_main)

add_executable(sim_core_tests
        tests/sim_core/TrendAnalysisTest.cpp
        tests/sim_core/StatisticsTest.cpp
        tests/sim_core/EnvironmentTest.cpp
        tests/sim_core/ClockErrorTest.cpp
        tests/sim_core/ClockUncertaintyTest.cpp
        tests/sim_core/SyncedClockTest.cpp
        tests/sim_core/ClockSampleTraceTest.cpp
        tests/sim_core/HomeRegionTest.cpp
        tests/sim_core/WaitingQueueStatsTest.cpp)

target_link_libraries(sim_core_tests
        sim_core
        GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(reliability_tests)
gtest_discover_tests(sim_core_tests)
gtest_discover_tests(ssi_sim_tests)
gtest_discover_tests(dsql_sim_tests)
gtest_discover_tests(sunstorm_sim_tests)
gtest_discover_tests(2pl_sim_tests)
gtest_discover_tests(cockroach_sim_tests)
