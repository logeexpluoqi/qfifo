CC ?= cc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Werror -pedantic
CPPFLAGS += -I..

BIN = test_qfifo
BIN_NOLIBC = test_qfifo_nolibc

.PHONY: all test clean
all: test

$(BIN): test_qfifo.c ../qfifo.c ../qfifo.h
	$(CC) $(CFLAGS) $(CPPFLAGS) test_qfifo.c ../qfifo.c -o $@

$(BIN_NOLIBC): test_qfifo.c ../qfifo.c ../qfifo.h
	$(CC) $(CFLAGS) $(CPPFLAGS) -DQFIFO_LIBC_UNDEPENDENT test_qfifo.c ../qfifo.c -o $@

test: $(BIN) $(BIN_NOLIBC)
	./$(BIN)
	./$(BIN_NOLIBC)

clean:
	rm -f $(BIN) $(BIN_NOLIBC)
