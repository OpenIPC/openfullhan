# SPDX-License-Identifier: GPL-2.0-only
# The SDK's media libraries for FH8626V100, on the fh_media module
CC := $(CROSS_COMPILE)gcc
CFLAGS ?= -Os
ALL_CFLAGS := $(CFLAGS) -std=gnu99 -Wall -Wextra -fPIC -fvisibility=hidden \
	-D_FILE_OFFSET_BITS=64 -I../../include/fh8852v100 \
	-I../../../kernel/fh8626v100

LIBS := libdsp.so
libdsp-objs := dsp/sys.o dsp/vpss.o dsp/venc.o dsp/h264.o dsp/rc.o

all: $(LIBS)

.SECONDARY:
.SECONDEXPANSION:
%.so: $$(%-objs)
	$(CC) -shared -Wl,-soname,$@ -Wl,-z,defs $(LDFLAGS) -o $@ $^ -lpthread -lm

%.o: %.c
	$(CC) $(ALL_CFLAGS) -MMD -c -o $@ $<

clean:
	rm -f $(LIBS) */*.o */*.d

-include $(wildcard */*.d)

.PHONY: all clean
