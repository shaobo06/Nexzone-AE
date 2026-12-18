CXX := g++
CXXFLAGS := -Wall -w -g -pthread -std=c++17 -I. -I/usr/include -L/usr/lib/x86_64-linux-gnu -Ilocal_include

all: main

main: main.o
	$(CXX) $(CXXFLAGS) -o $@ $^ -lstdc++fs -lboost_system -lboost_filesystem -lboost_serialization

main.o: main.cpp $(wildcard include/*.hpp include/*.h include/zone/*.hpp include/zone/*.h)
	$(CXX) $(CXXFLAGS) -c -o $@ main.cpp

clean:
	rm -f main main.o

.PHONY: all clean
