cmake_minimum_required(VERSION 3.14)
project(GeoDist_DB_Evaluator)

set(CMAKE_CXX_STANDARD 14)

find_package(PkgConfig REQUIRED)
find_package(Boost REQUIRED)
pkg_check_modules(JSONCPP REQUIRED IMPORTED_TARGET jsoncpp)

include_directories(reliability/availability)

# Create a library for the availability logic
add_library(reliability
        reliability/availability/AbstractAvailabilityEvaluator.cpp
        reliability/availability/AbstractAvailabilityEvaluator.h
        reliability/availability/IndependentNodesRandomDataPlacementAvailabilityEvaluator.cpp
        reliability/availability/IndependentNodesRandomDataPlacementAvailabilityEvaluator.h
        reliability/availability/DependentNodesRandomDataPlacementAvailabilityEvaluator.cpp
        reliability/availability/DependentNodesRandomDataPlacementAvailabilityEvaluator.h
        reliability/availability/DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator.cpp
        reliability/availability/DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluator.h
        reliability/availability/DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator.cpp
        reliability/availability/DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculator.h
        reliability/availability/AvailabilityEvaluatorFactory.cpp
        reliability/availability/AvailabilityEvaluatorFactory.h
)

target_link_libraries(reliability PRIVATE Boost::boost)

add_executable(GeoDist_DB_Evaluator compute_avail_main.cpp
        reliability/data_placement/DataPlacementStrategy.cpp
        reliability/data_placement/DataPlacementStrategy.h)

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
        tests/IndependentNodesAvailabilityEvaluatorTest.cpp
        tests/DependentNodesAvailabilityEvaluatorTest.cpp
        tests/DependentNodesSingleHomeRegionDataPlacementAvailabilityEvaluatorTest.cpp
        tests/DependentNodesMultipleHomeRegionsDataPlacementAvailabilityCalculatorTest.cpp
        tests/AvailabilityEvaluatorFactoryTest.cpp)

target_link_libraries(reliability_tests
        reliability
        GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(reliability_tests)
