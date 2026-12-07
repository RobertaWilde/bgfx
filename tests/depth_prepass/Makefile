CXX ?= g++

CPPFLAGS ?= -I../../include
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion

TARGET := depth_prepass_check
SOURCES := depth_prepass_check.cpp ../../src/depth_prepass.cpp
HEADER := ../../include/bgfx/depth_prepass.h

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
