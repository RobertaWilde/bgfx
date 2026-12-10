cmake_minimum_required(VERSION 3.16)
project(vertex_buffer_alignment LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(bgfx_vertex_buffer_alignment STATIC
	${CMAKE_CURRENT_SOURCE_DIR}/../../src/vertex_buffer_alignment.cpp
)
target_include_directories(bgfx_vertex_buffer_alignment PUBLIC
	${CMAKE_CURRENT_SOURCE_DIR}/../../include
)

add_executable(vertex_buffer_alignment_check
	vertex_buffer_alignment_check.cpp
)
target_link_libraries(vertex_buffer_alignment_check PRIVATE bgfx_vertex_buffer_alignment)

add_executable(benchmark_vertex_buffer_alignment
	benchmark_vertex_buffer_alignment.cpp
)
target_link_libraries(benchmark_vertex_buffer_alignment PRIVATE bgfx_vertex_buffer_alignment)

enable_testing()
add_test(NAME vertex_buffer_alignment_check COMMAND vertex_buffer_alignment_check)
