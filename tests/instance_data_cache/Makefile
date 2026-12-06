CXX ?= g++

CPPFLAGS ?= -I../../include -I../../src
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion

TARGET := instance_data_cache_check
SOURCES := instance_data_cache_check.cpp ../../src/instance_data_cache.cpp
HEADER := ../../include/bgfx/instance_data_cache.h

.PHONY: all test perf clean

all: $(TARGET)

$(TARGET): $(SOURCES) $(HEADER)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(SOURCES) -o $@

test: $(TARGET)
	./$(TARGET) --test-only

perf: $(TARGET)
	./$(TARGET) --require-perf

clean:
	rm -f $(TARGET)
