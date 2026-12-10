ROOT := ../..
CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Werror -I$(ROOT)/include
LDFLAGS ?=

COMMON_SRC := $(ROOT)/src/vertex_buffer_alignment.cpp
COMMON_HDR := $(ROOT)/include/bgfx/vertex_buffer_alignment.h

.PHONY: all test perf asan tsan clean

all: test

test: vertex_buffer_alignment_check
	./vertex_buffer_alignment_check

perf: benchmark_vertex_buffer_alignment
	./benchmark_vertex_buffer_alignment

vertex_buffer_alignment_check: vertex_buffer_alignment_check.cpp $(COMMON_SRC) $(COMMON_HDR)
	$(CXX) $(CXXFLAGS) -pthread vertex_buffer_alignment_check.cpp $(COMMON_SRC) -o $@ $(LDFLAGS)

benchmark_vertex_buffer_alignment: benchmark_vertex_buffer_alignment.cpp $(COMMON_SRC) $(COMMON_HDR)
	$(CXX) $(CXXFLAGS) -pthread benchmark_vertex_buffer_alignment.cpp $(COMMON_SRC) -o $@ $(LDFLAGS)

asan:
	$(CXX) $(CXXFLAGS) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -pthread \
		vertex_buffer_alignment_check.cpp $(COMMON_SRC) -o vertex_buffer_alignment_check_asan
	./vertex_buffer_alignment_check_asan

tsan:
	$(CXX) $(CXXFLAGS) -O1 -g -fsanitize=thread -pthread \
		vertex_buffer_alignment_check.cpp $(COMMON_SRC) -o vertex_buffer_alignment_check_tsan
	./vertex_buffer_alignment_check_tsan

clean:
	rm -f vertex_buffer_alignment_check benchmark_vertex_buffer_alignment \
		vertex_buffer_alignment_check_asan vertex_buffer_alignment_check_tsan
