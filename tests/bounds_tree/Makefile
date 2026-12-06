CXX ?= g++

CPPFLAGS ?= -I../../include -I../../src
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion

TARGET := bounds_tree_check
SOURCES := bounds_tree_check.cpp ../../src/bounds_tree.cpp
HEADER := ../../include/bgfx/bounds_tree.h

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
