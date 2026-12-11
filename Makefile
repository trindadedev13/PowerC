CC = clang
CFLAGS = -O3 -Wall -Wextra

all: test

clean:
	rm -rf generated
	rm -rf clambda cstructs test

clambda: clambda.c
	$(CC) $(CFLAGS) -o $@ $^

cstructs: cstructs.c
	$(CC) $(CFLAGS) -o $@ $^

test: clambda cstructs test.c test.h
	./cstructs -o generated/1 test.c
	./clambda -o generated/2 generated/1/test.c
	$(CC) $(CFLAGS) -o test generated/2/test.c
