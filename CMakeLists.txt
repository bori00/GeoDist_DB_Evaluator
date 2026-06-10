cmake_minimum_required(VERSION 4.0)
project(GeoDist_DB_Evaluator)

set(CMAKE_CXX_STANDARD 14)

include_directories(reliability/availability)

add_executable(GeoDist_DB_Evaluator
        reliability/availability/AbstractAvailabilityEvaluator.cpp
        reliability/availability/AbstractAvailabilityEvaluator.h
        compute_avail_main.cpp)
