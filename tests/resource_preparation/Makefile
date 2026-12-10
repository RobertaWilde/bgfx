CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wshadow
CPPFLAGS ?= -I../../examples/common -I.
LDLIBS ?= -lpthread

COMPONENT := ../../examples/common/resource_preparation.cpp
HEADER := ../../examples/common/resource_preparation.h
SUPPORT := resource_test_support.h

TEST_BIN := resource_preparation_tests
BENCH_BIN := benchmark_resource_preparation
RACE_BIN := race_repro

.PHONY: all test quick bench race soak clean

all: $(TEST_BIN) $(BENCH_BIN) $(RACE_BIN)

$(TEST_BIN): test_resource_preparation.cpp $(COMPONENT) $(HEADER) $(SUPPORT)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) test_resource_preparation.cpp $(COMPONENT) -o $@ $(LDLIBS)

$(BENCH_BIN): benchmark_resource_preparation.cpp $(COMPONENT) $(HEADER) $(SUPPORT)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) benchmark_resource_preparation.cpp $(COMPONENT) -o $@ $(LDLIBS)

$(RACE_BIN): race_repro.cpp $(COMPONENT) $(HEADER) $(SUPPORT)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) race_repro.cpp $(COMPONENT) -o $@ $(LDLIBS)

test: $(TEST_BIN)
	./$(TEST_BIN)

quick: $(TEST_BIN)
	./$(TEST_BIN) --quick

bench: $(BENCH_BIN)
	./$(BENCH_BIN)

race: $(RACE_BIN)
	./$(RACE_BIN) --count=5000 --threads=64 --rounds=20

soak: $(TEST_BIN)
	./$(TEST_BIN) --soak-seconds=7200

clean:
	rm -f $(TEST_BIN) $(BENCH_BIN) $(RACE_BIN)
