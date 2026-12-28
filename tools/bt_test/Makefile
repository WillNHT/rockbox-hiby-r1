# Host test for the Bluetooth dual output: the jack kept in step with the
# headset (firmware/target/hosted/pcm-mirror-sync.h).
#
#   make        build
#   make test   build and run
#
# Needs nothing but a C compiler.

HOSTED  := ../../firmware/target/hosted
CC      ?= gcc
CFLAGS  ?= -O2 -g -std=gnu99 -Wall -Wextra -I$(HOSTED)
LDFLAGS ?= -lm

BIN := mirror_test

all: $(BIN)

$(BIN): mirror_test.c $(HOSTED)/pcm-mirror-sync.h
	$(CC) $(CFLAGS) -o $@ mirror_test.c $(LDFLAGS)

test: $(BIN)
	./$(BIN)

clean:
	rm -f $(BIN) $(BIN).exe

.PHONY: all test clean
