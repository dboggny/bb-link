# Plain host test for the weather meter packet decoder (no Arduino libraries needed).
CXX ?= g++
CXXFLAGS = -std=c++11 -Wall -Wextra -I../../src/bb-link

all: WxPacketTest

WxPacketTest: WxPacketTest.cpp ../../src/bb-link/WxPacket.h
	$(CXX) $(CXXFLAGS) -o $@ WxPacketTest.cpp -lm

run: all
	./WxPacketTest

clean:
	rm -f WxPacketTest
