CXX ?= g++

CPPFLAGS ?= -I../../include
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion

TARGET := geometry_expansion_check
SOURCES := geometry_expansion_check.cpp ../../src/geometry_expansion.cpp
HEADER := ../../include/bgfx/geometry_expansion.h ../../src/geometry_expansion.cpp

.PHONY: all test perf clean

all: $(TARGET)

$(TARGET): $(SOURCES) $(HEADER)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(SOURCES) -o $@

test: $(TARGET)
	./$(TARGET) --test-only

perf: $(TARGET)
	./$(TARGET) --require-perf

check: test perf

clean:
	rm -f $(TARGET)
