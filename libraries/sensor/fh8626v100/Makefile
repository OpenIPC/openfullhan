# SPDX-License-Identifier: GPL-2.0-only
# Sensor libraries for FH8626V100, on libmipi of ../../media/fh8626v100
CC := $(CROSS_COMPILE)gcc
CFLAGS ?= -Os
MEDIA := ../../media/fh8626v100
ALL_CFLAGS := $(CFLAGS) -std=gnu99 -Wall -Wextra -fPIC -fvisibility=hidden \
	-I../../include/fh8852v100 -I$(MEDIA)/mipi

SENSORS := gc1054_mipi gc2053_mipi gc2083_mipi sc1345_mipi sc2336_mipi

all: $(SENSORS:%=lib%.so)

.SECONDARY:
lib%.so: %.o i2c.o $(MEDIA)/libmipi.so
	$(CC) -shared -Wl,-soname,$@ -Wl,-z,defs $(LDFLAGS) -o $@ $^

%.o: %.c
	$(CC) $(ALL_CFLAGS) -MMD -c -o $@ $<

clean:
	rm -f lib*.so *.o *.d

-include $(wildcard *.d)

.PHONY: all clean
