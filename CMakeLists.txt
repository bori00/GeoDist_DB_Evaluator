cmake_minimum_required(VERSION 3.14)
project(GeoDist_DB_Evaluator)

set(CMAKE_CXX_STANDARD 14)

find_package(PkgConfig REQUIRED)
find_package(Boost REQUIRED)
pkg_check_modules(JSONCPP REQUIRED IMPORTED_TARGET jsoncpp)

include_directories(reliability/mttr_success_prob)

# Create a library for the mttr_success_prob logic
add_library(reliability
        reliability/mttr_success_prob/AbstractMTTRSuccessProbEvaluator.cpp
        reliability/mttr_success_prob/AbstractMTTRSuccessProbEvaluator.h
        reliability/mttr_success_prob/Environment.h
        reliability/mttr_success_prob/DataUsage.h
        reliability/mttr_success_prob/IndepNodesRandomPlacementMTTRSuccessProbEvaluator.cpp
        reliability/mttr_success_prob/IndepNodesRandomPlacementMTTRSuccessProbEvaluator.h
        reliability/mttr_success_prob/DepNodesRandomPlacementMTTRSuccessProbEvaluator.cpp
        reliability/mttr_success_prob/DepNodesRandomPlacementMTTRSuccessProbEvaluator.h
        reliability/mttr_success_prob/DepNodesSingleRegionPlacementMTTRSuccessProbEvaluator.cpp
        reliability/mttr_success_prob/DepNodesSingleRegionPlacementMTTRSuccessProbEvaluator.h
        reliability/mttr_success_prob/DepNodesMultiRegionPlacementMTTRSuccessProbEvaluator.cpp
        reliability/mttr_success_prob/DepNodesMultiRegionPlacementMTTRSuccessProbEvaluator.h
        reliability/mttr_success_prob/MTTRSuccessProbEvaluatorFactory.cpp
        reliability/mttr_success_prob/MTTRSuccessProbEvaluatorFactory.h
        reliability/mttr_success_prob/AvailabilityCalculator.cpp
        reliability/mttr_success_prob/AvailabilityCalculator.h
        reliability/mttr_success_prob/DurabilityCalculator.cpp
        reliability/mttr_success_prob/DurabilityCalculator.h
)

target_link_libraries(reliability PRIVATE Boost::boost)

add_executable(GeoDist_DB_Evaluator compute_avail_main.cpp
        reliability/data_placement/PlacementStrategy.cpp
        reliability/data_placement/PlacementStrategy.h)

configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/environment_constants.json
        ${CMAKE_CURRENT_BINARY_DIR}/environment_constants.json
        COPYONLY
)

target_link_libraries(GeoDist_DB_Evaluator PRIVATE reliability PkgConfig::JSONCPP Boost::boost)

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
        tests/IndepNodesMTTRSuccessProbEvaluatorTest.cpp
        tests/DepNodesMTTRSuccessProbEvaluatorTest.cpp
        tests/DepNodesSingleRegionPlacementMTTRSuccessProbEvaluatorTest.cpp
        tests/DepNodesMultiRegionPlacementMTTRSuccessProbEvaluatorTest.cpp
        tests/MTTRSuccessProbEvaluatorFactoryTest.cpp
        tests/AvailabilityCalculatorTest.cpp
        tests/DurabilityCalculatorTest.cpp)

target_link_libraries(reliability_tests
        reliability
        GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(reliability_tests)
