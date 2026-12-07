CXX ?= g++

CPPFLAGS ?= -I../../include
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion
LDFLAGS ?=

TARGET := bloom_check
SOURCES := bloom_check.cpp ../../src/bloom.cpp
HEADER := ../../include/bgfx/bloom.h

.PHONY: all test perf clean

all: $(TARGET)

$(TARGET): $(SOURCES) $(HEADER)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(SOURCES) -o $@ $(LDFLAGS)

test: $(TARGET)
	./$(TARGET)

perf: $(TARGET)
	./$(TARGET) --require-perf

check: test perf

clean:
	rm -f $(TARGET)
