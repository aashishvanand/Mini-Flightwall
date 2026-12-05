# Host-side tests for the firmware's pure logic (logic.h): make -C tests/firmware
CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined
SKETCH := ../../matrix64/03_aircraft_display

test: test_logic
	./test_logic

test_logic: test_logic.cpp $(SKETCH)/logic.h
	$(CXX) $(CXXFLAGS) -I$(SKETCH) -o $@ test_logic.cpp

clean:
	rm -f test_logic

.PHONY: test clean
