# Plain host test for the APRS weather packet builder (no Arduino libraries needed).
CXX ?= g++
CXXFLAGS = -std=c++11 -Wall -Wextra -I../../src/bb-link

all: WxAprsTest

WxAprsTest: WxAprsTest.cpp ../../src/bb-link/WxAprs.h ../../src/bb-link/WxPacket.h
	$(CXX) $(CXXFLAGS) -o $@ WxAprsTest.cpp -lm

run: all
	./WxAprsTest

clean:
	rm -f WxAprsTest
