cmake_minimum_required(VERSION 3.20)
project(quant_lob VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Build type defaults to Release for benchmarks
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Optimization flags - avoid -flto for benchmarks (conflicts with benchmark::benchmark_main)
# Avoid -march=native on CI runners (different arch)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O3 -mtune=native")
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -DNDEBUG")
    # Disable LTO for benchmarks (conflicts with benchmark::benchmark_main)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -fno-lto")
elseif(MSVC)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /O2 /arch:AVX2")
endif()

# Find Google Benchmark
find_package(benchmark REQUIRED)

# Find Threads for atomic operations
find_package(Threads REQUIRED)

# Main library
add_library(lob STATIC
    src/order_book.cpp
    src/matching_engine.cpp
    src/memory_pool.cpp
    src/order.cpp
    src/self_trade_prevention.cpp
)

target_include_directories(lob PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(lob PUBLIC Threads::Threads)

# Benchmark executable (no LTO)
add_executable(lob_benchmark
    bench/order_book_benchmark.cpp
)

target_link_libraries(lob_benchmark lob benchmark::benchmark_main Threads::Threads)
set_target_properties(lob_benchmark PROPERTIES
    LINK_FLAGS "-fno-lto"
)

# Unit tests - separate executables to avoid multiple main()
add_executable(lob_order_book_tests
    test/order_book_test.cpp
)
target_link_libraries(lob_order_book_tests lob Threads::Threads)

add_executable(lob_matching_engine_tests
    test/matching_engine_test.cpp
)
target_link_libraries(lob_matching_engine_tests lob Threads::Threads)

# Install targets
install(TARGETS lob
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
)
install(DIRECTORY include/ DESTINATION include)