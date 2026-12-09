cmake_minimum_required(VERSION 3.16)
project(background_transform_component_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(background_transform_tests
    test_background_transform.cpp
    ../../examples/common/background_transform.cpp
)
target_include_directories(background_transform_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/common"
)
find_package(Threads REQUIRED)
target_link_libraries(background_transform_tests PRIVATE Threads::Threads)

add_executable(background_transform_bench
    benchmark_background_transform.cpp
    ../../examples/common/background_transform.cpp
)
target_include_directories(background_transform_bench PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/common"
)
target_link_libraries(background_transform_bench PRIVATE Threads::Threads)

enable_testing()
add_test(
    NAME background_transform_quick
    COMMAND background_transform_tests --quick --skip-bench
)
