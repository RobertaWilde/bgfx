cmake_minimum_required(VERSION 3.16)
project(resource_preparation_component_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

set(COMPONENT_SOURCE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/common/resource_preparation.cpp"
)
set(INCLUDE_DIRS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/common"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

function(add_resource_target target source)
    add_executable(${target} ${source} ${COMPONENT_SOURCE})
    target_include_directories(${target} PRIVATE ${INCLUDE_DIRS})
    target_link_libraries(${target} PRIVATE Threads::Threads)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow)
    endif()
endfunction()

add_resource_target(resource_preparation_tests test_resource_preparation.cpp)
add_resource_target(resource_preparation_bench benchmark_resource_preparation.cpp)
add_resource_target(resource_race_repro race_repro.cpp)

enable_testing()

add_test(
    NAME resource_preparation_quick
    COMMAND resource_preparation_tests --quick
)
add_test(
    NAME resource_preparation_bench_quick
    COMMAND resource_preparation_bench --quick
)
add_test(
    NAME resource_race_repro
    COMMAND resource_race_repro --count=2000 --threads=64 --rounds=5
)
add_test(
    NAME resource_preparation_soak_smoke
    COMMAND resource_preparation_tests --quick --soak-seconds=2
)
