cmake_minimum_required(VERSION 3.16)
project(render_target_pool_component_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(render_target_pool_tests
    test_render_target_pool.cpp
    ../../examples/common/render_target_pool.cpp
)
target_include_directories(render_target_pool_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/common"
)
find_package(Threads REQUIRED)
target_link_libraries(render_target_pool_tests PRIVATE Threads::Threads)

add_executable(render_target_pool_bench
    benchmark_render_target_pool.cpp
    ../../examples/common/render_target_pool.cpp
)
target_include_directories(render_target_pool_bench PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/common"
)
target_link_libraries(render_target_pool_bench PRIVATE Threads::Threads)

enable_testing()
add_test(
    NAME render_target_pool_quick
    COMMAND render_target_pool_tests --quick
)
add_test(
    NAME render_target_pool_bench_quick
    COMMAND render_target_pool_bench --quick
)
