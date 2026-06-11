cmake_minimum_required(VERSION 4.0)
project(GeoDist_DB_Evaluator)

set(CMAKE_CXX_STANDARD 14)

find_package(PkgConfig REQUIRED)
find_package(Boost REQUIRED)
pkg_check_modules(JSONCPP REQUIRED IMPORTED_TARGET jsoncpp)

include_directories(reliability/availability)

add_executable(GeoDist_DB_Evaluator
        reliability/availability/AbstractAvailabilityEvaluator.cpp
        reliability/availability/AbstractAvailabilityEvaluator.h
        compute_avail_main.cpp
        reliability/availability/IndependentNodesAvailabilityEvaluator.cpp
        reliability/availability/IndependentNodesAvailabilityEvaluator.h)

configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/environment_constants.json
        ${CMAKE_CURRENT_BINARY_DIR}/environment_constants.json
        COPYONLY
)

target_link_libraries(GeoDist_DB_Evaluator PRIVATE PkgConfig::JSONCPP Boost::boost)
