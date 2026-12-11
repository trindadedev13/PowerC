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

test: clambda cstructs test.h test.c
	mkdir -p generated/stage
	./cstructs test.h generated/stage/test.h
	./clambda -H generated/stage/test.h generated/test.h
	./cstructs test.c generated/stage/test.c
	./clambda generated/stage/test.c generated/test_clambdas.c
	$(CC) $(CFLAGS) -o test generated/test_clambdas.c