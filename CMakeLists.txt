cmake_minimum_required(VERSION 3.20)
project(quant_lob VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(QUANT_LOB_BUILD_BENCH "Build the microbenchmark executable" ON)

find_package(Threads REQUIRED)

add_library(lob STATIC
    src/order_book.cpp
    src/matching_engine.cpp
    src/memory_pool.cpp
    src/order.cpp
    src/price_level.cpp
)

target_include_directories(lob PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(lob PUBLIC cxx_std_20)
target_link_libraries(lob PUBLIC Threads::Threads)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(lob PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(lob_order_book_tests test/order_book_test.cpp)
target_link_libraries(lob_order_book_tests PRIVATE lob)

add_executable(lob_matching_engine_tests test/matching_engine_test.cpp)
target_link_libraries(lob_matching_engine_tests PRIVATE lob)

if(QUANT_LOB_BUILD_BENCH)
    add_executable(lob_benchmark bench/order_book_benchmark.cpp)
    target_link_libraries(lob_benchmark PRIVATE lob)
endif()

enable_testing()
add_test(NAME lob_order_book_tests COMMAND lob_order_book_tests)
add_test(NAME lob_matching_engine_tests COMMAND lob_matching_engine_tests)

install(TARGETS lob
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
)
install(DIRECTORY include/ DESTINATION include)
