CC = clang
CFLAGS = -O3 -Wall -Wextra

all: test

clambda: clambda.c
	$(CC) $(CFLAGS) -o $@ $^

cstructs: cstructs.c
	$(CC) $(CFLAGS) -o $@ $^

test: clambda cstructs
	./cstructs main.c generated/main_cstructs.c
	./clambda generated/main_cstructs.c generated/main_clambdas.c
	$(CC) $(CFLAGS) -o main generated/main_clambdas.c