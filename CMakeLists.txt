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

# Shared simulator core (sim_core).
#
# Header-only on purpose: the trend-analysis and statistics helpers are `inline`
# so the compiler still inlines them at every call site. Moving them into a
# compiled translation unit would change floating-point contraction and could
# perturb simulation results in the last bits. See sim_core/utils/TrendAnalysis.h.
add_library(sim_core INTERFACE)
target_include_directories(sim_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_sources(sim_core INTERFACE
        sim_core/utils/DataPoint.h
        sim_core/utils/TrendAnalysis.h
        sim_core/utils/Statistics.h
        sim_core/utils/SimulationStatus.h
        sim_core/utils/PlotScript.h
        sim_core/result/SimulationResult.h
        sim_core/core/FamilyBSimulatorBase.h
        sim_core/batch/BatchCommon.h
        sim_core/batch/FamilyBBatchRunner.h
        sim_core/batch/FamilyABatchRunner.h
        sim_core/convergence/ConvergenceDriver.h)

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

add_executable(2pl_main
        2pl_simulator/main.cpp
        2pl_simulator/TxnCategory.h
        2pl_simulator/Table.h
        2pl_simulator/Database.h
        2pl_simulator/LockingSystem.h
        2pl_simulator/LocksOfKey.h
        2pl_simulator/TxnTableDataAccessPattern.h
        2pl_simulator/Key.h
        2pl_simulator/Transaction.h
        2pl_simulator/Workload.h
        2pl_simulator/Simulator.h
        2pl_simulator/SimulationResult.h
        2pl_simulator/LockUtilisationCalculator.h)

target_link_libraries(2pl_main PRIVATE sim_core PkgConfig::JSONCPP)

add_executable(2pl_eval_batch
        2pl_simulator/main_eval_batch.cpp
        2pl_simulator/TxnCategory.h
        2pl_simulator/Table.h
        2pl_simulator/Database.h
        2pl_simulator/LockingSystem.h
        2pl_simulator/LocksOfKey.h
        2pl_simulator/TxnTableDataAccessPattern.h
        2pl_simulator/Key.h
        2pl_simulator/Transaction.h
        2pl_simulator/Workload.h
        2pl_simulator/Simulator.h
        2pl_simulator/SimulationResult.h
        2pl_simulator/LockUtilisationCalculator.h)

target_link_libraries(2pl_eval_batch PRIVATE sim_core PkgConfig::JSONCPP)

add_executable(dsql_eval_batch
        dsql_simulator/main_eval_dsql_batch.cpp
        dsql_simulator/DSQLTxnCategory.h
        dsql_simulator/DSQLTable.h
        dsql_simulator/DSQLDatabase.h
        dsql_simulator/DSQLTxnTableDataAccessPattern.h
        dsql_simulator/DSQLKey.h
        dsql_simulator/DSQLTransaction.h
        dsql_simulator/DSQLWorkload.h
        dsql_simulator/AccessDataOfKey.h
        dsql_simulator/AdjudicatorSystem.h
        dsql_simulator/DSQLLatencyCalculator.h
        dsql_simulator/DSQLSimulator.h)

target_link_libraries(dsql_eval_batch PRIVATE sim_core PkgConfig::JSONCPP)

add_executable(ssi_eval_batch
        singleregion_ssi_simulator/main_eval_ssi_batch.cpp
        singleregion_ssi_simulator/TxnCategory.h
        singleregion_ssi_simulator/Table.h
        singleregion_ssi_simulator/Database.h
        singleregion_ssi_simulator/SSIManager.h
        singleregion_ssi_simulator/SSILockData.h
        singleregion_ssi_simulator/TxnTableDataAccessPattern.h
        singleregion_ssi_simulator/Key.h
        singleregion_ssi_simulator/Transaction.h
        singleregion_ssi_simulator/Workload.h
        singleregion_ssi_simulator/SSILatencyCalculator.h
        singleregion_ssi_simulator/SSISimulator.h)

target_link_libraries(ssi_eval_batch PRIVATE sim_core PkgConfig::JSONCPP)

add_executable(sunstorm_eval_batch
        sunstorm_simulator/main_eval_sunstorm_batch.cpp
        sunstorm_simulator/TxnCategory.h
        sunstorm_simulator/Table.h
        sunstorm_simulator/Database.h
        sunstorm_simulator/ConcurrencyController.h
        sunstorm_simulator/TxnTableDataAccessPattern.h
        sunstorm_simulator/Key.h
        sunstorm_simulator/Transaction.h
        sunstorm_simulator/Workload.h
        sunstorm_simulator/SunstormLatencyCalculator.h
        sunstorm_simulator/Simulator.h)

target_link_libraries(sunstorm_eval_batch PRIVATE sim_core PkgConfig::JSONCPP)

add_executable(cockroach_eval_batch
        cockroach_simulation/main_eval_cockroach_batch.cpp
        cockroach_simulation/ConcurrencyController.cpp
        cockroach_simulation/DeadlockDetector.cpp
        cockroach_simulation/Simulator.cpp
        cockroach_simulation/TxnCategory.h
        cockroach_simulation/Key.h
        cockroach_simulation/Transaction.h
        cockroach_simulation/Workload.h
        cockroach_simulation/ConcurrencyController.h
        cockroach_simulation/DeadlockDetector.h
        cockroach_simulation/Simulator.h
        cockroach_simulation/SimulationResult.h
        cockroach_simulation/LockUtilisationCalculator.h)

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
        tests/performance/SingleRegionSpannerLatencyAndAbortEstimatorTest.cpp
        tests/performance/DSQLLatencyCalculatorTest.cpp
        tests/performance/SunstormLatencyCalculatorTest.cpp
        tests/performance/SSILatencyCalculatorTest.cpp
        cockroach_simulation/DeadlockDetector.cpp
        cockroach_simulation/ConcurrencyController.cpp
        cockroach_simulation/Simulator.cpp)

target_link_libraries(reliability_tests
        reliability
        performance
        sim_core
        GTest::gtest_main)

add_executable(sim_core_tests
        tests/sim_core/TrendAnalysisTest.cpp
        tests/sim_core/StatisticsTest.cpp)

target_link_libraries(sim_core_tests
        sim_core
        GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(reliability_tests)
gtest_discover_tests(sim_core_tests)
