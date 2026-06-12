CXX ?= g++

SOURCES=test_lits.cpp ../util.c
DEPS=${SOURCES} ../util.h

FLAGS=-I . -std=c++14 -march=native -Wno-deprecated-declarations -Wall

all: test_lits test_lits_debug

clean:
	rm -f test_lits test_lits_debug

test_lits: ${DEPS} Makefile
	${CXX} -o $@ ${FLAGS} -O3 -DNDEBUG ${SOURCES} -lpthread -lm

test_lits_debug: ${DEPS} Makefile
	${CXX} -o $@ ${FLAGS} -g ${SOURCES} -lpthread -lm
