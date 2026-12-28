# Host tests for the debug log, the crash log and the report made of them.
#
#   make        build
#   make test   build and run; the last part signs in and sends reports to
#               a stand-in for GitHub with this machine's curl
#
# Builds the sources as they are; stubs/ stands in for config.h and system.h.

HOSTED  := ../../firmware/target/hosted
COMMON  := ../../firmware/common
APPS    := ../../apps
CC      ?= gcc
SAN     ?= -fsanitize=address,undefined -fno-sanitize-recover=all
CFLAGS  ?= -O1 -g -std=gnu99 -Wall -Wextra -Wno-implicit-fallthrough -Wno-pointer-sign
CFLAGS  += $(SAN) -DTRAIL_FILE='"card/trail"' -DBOOT_ID='"card/boot_id"' \
           -DREPORT_APP='"Iv23test"' \
           -Istubs -I$(HOSTED) -I$(APPS) -I../../firmware/include -I../../lib/fixedpoint

SRC := log_test.c $(HOSTED)/debuglog-linux.c $(HOSTED)/crashlog-linux.c \
       $(COMMON)/vuprintf.c $(COMMON)/ap_int.c ../../lib/fixedpoint/fixedpoint.c

all: log_test

log_test: $(SRC) $(APPS)/hiby_report.c $(HOSTED)/debuglog-linux.h $(wildcard stubs/*.h)
	$(CC) $(CFLAGS) -o $@ $(SRC) -lpthread

test: log_test
	./log_test
	python3 post_test.py

clean:
	rm -rf log_test card

.PHONY: all test clean
