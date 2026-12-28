# Host harness for the framebuffer driver and the display benchmark.
#
#   make        build
#   make test   build and run
#   make mips   the same for the R1's CPU, under qemu: catches what only
#               breaks there (gcc-mipsel-linux-gnu, qemu-user-static)
#
# firmware/target/hosted/lcd-linuxfb.c and lcd-layers.c are the R1's own,
# built against Rockbox's own headers with the R1's config. What they talk
# to - /dev/fb0, the touch panel, the clock - is display_test.c, by way of
# the linker's --wrap.

ROOT    := ../..
CC      ?= gcc
CFLAGS  ?= -O2 -g
FLAGS   := -std=gnu99 -Wall -W -Wno-pointer-sign -Wno-unused-result \
           -Wno-override-init -Wno-format -U_FORTIFY_SOURCE \
           -D_GNU_SOURCE=1 -DROCKBOX -DHIBY_R1 -DAPPLICATION -DMEMORYSIZE=16
FW      := $(ROOT)/firmware
INC     := -Istubs -I$(FW)/target/hosted/hiby/r1 -I$(FW)/target/hosted/hiby \
           -I$(FW)/target/hosted -I$(FW) -I$(FW)/export -I$(FW)/include \
           -I$(FW)/kernel/include -I$(ROOT)/apps -I$(ROOT)/apps/gui \
           -I$(ROOT)/apps/recorder -I$(ROOT)/lib/rbcodec \
           -I$(ROOT)/lib/rbcodec/dsp -I$(ROOT)/lib/rbcodec/metadata \
           -I$(ROOT)/lib/rbcodec/codecs -I$(ROOT)/lib/fixedpoint \
           -I$(ROOT)/lib/skin_parser -I$(ROOT)/lib/tlsf/src

DEVICE  := $(ROOT)/apps/display_bench.c $(ROOT)/apps/canvas.c \
           $(FW)/target/hosted/lcd-linuxfb.c $(FW)/drivers/lcd-layers.c \
           $(FW)/drivers/lcd-transition.c
SRC     := display_test.c $(DEVICE) $(FW)/common/crc32.c
WRAP    := open close read ioctl mmap poll clock_gettime nanosleep
BIN     := display_test

all: $(BIN)

$(BIN): $(SRC) $(FW)/export/lcd.h $(FW)/export/lcd-layers.h $(wildcard stubs/*.h)
	$(CC) $(CFLAGS) $(FLAGS) $(INC) -o $@ $(SRC) \
	    $(foreach w,$(WRAP),-Wl,--wrap=$(w))

test: $(BIN)
	./$(BIN)

# glibc's 32-bit names for what is wrapped
WRAP32  := open64:open mmap64:mmap __clock_gettime64:clock_gettime \
           __nanosleep64:nanosleep __ioctl_time64:ioctl
MIPSCC  ?= mipsel-linux-gnu-gcc
QEMU    ?= qemu-mipsel-static
mips:
	$(MIPSCC) -static -O2 -march=mips32r2 -mhard-float -Umips -Werror \
	    $(FLAGS) $(INC) -o $(BIN)_mips $(SRC) \
	    $(foreach w,$(WRAP),-Wl,--wrap=$(w)) \
	    $(foreach w,$(WRAP32),-Wl,--wrap=$(firstword $(subst :, ,$(w)))\
	        -Wl,--defsym=__wrap_$(subst :,=__wrap_,$(w)))
	mkdir -p out_mips && cd out_mips && $(QEMU) ../$(BIN)_mips

clean:
	rm -rf $(BIN) $(BIN)_mips out out_mips

.PHONY: all test mips clean
