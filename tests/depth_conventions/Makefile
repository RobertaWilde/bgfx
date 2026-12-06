CXX ?= g++

CPPFLAGS ?= -I../../include
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion
LDFLAGS ?=

TARGET := depth_conventions_check
SOURCES := depth_conventions_check.cpp ../../src/depth_conventions.cpp
HEADER := ../../include/bgfx/depth_conventions.h

.PHONY: all test perf clean

all: $(TARGET)

$(TARGET): $(SOURCES) $(HEADER)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(SOURCES) -o $@ $(LDFLAGS)

test: $(TARGET)
	./$(TARGET) --test-only

perf: $(TARGET)
	./$(TARGET) --require-perf

check: test perf

clean:
	rm -f $(TARGET)
