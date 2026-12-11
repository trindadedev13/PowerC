CC = clang
CFLAGS = -O3 -Wall -Wextra

all: init build/test

init:
	mkdir -p build

clean:
	rm -rf build
	rm -rf test

build/clambda: tools/clambda.c
	$(CC) $(CFLAGS) -o $@ $^

build/cstructs: tools/cstructs.c
	$(CC) $(CFLAGS) -o $@ $^

build/test: build/clambda build/cstructs test.c test.h
	./build/cstructs -o build/1 test.c
	./build/clambda -o build/2 build/1/test.c
	$(CC) $(CFLAGS) -o build/test build/2/test.c
