# SPDX-License-Identifier: GPL-2.0-only
# Sensor libraries for FH8852V201, on libmipi of ../../media/fh8852v201
CC := $(CROSS_COMPILE)gcc
CFLAGS ?= -Os
MEDIA := ../../media/fh8852v201
ALL_CFLAGS := $(CFLAGS) -std=gnu99 -Wall -Wextra -fPIC -fvisibility=hidden \
	-I../../include/fh8852v200 -I../../media/fh8626v100

SENSORS := cv2003_mipi gc2053_mipi
# With the interface of sensor.c
TABLE_SENSORS := gc1054_mipi gc2083_mipi sc1345_mipi sc2336_mipi

all: $(SENSORS:%=lib%.so) $(TABLE_SENSORS:%=lib%.so)

.SECONDARY:
$(TABLE_SENSORS:%=lib%.so): sensor.o

lib%.so: %.o i2c.o $(MEDIA)/libmipi.so
	$(CC) -shared -Wl,-soname,$@ -Wl,-z,defs $(LDFLAGS) -o $@ $^

i2c.o: ../fh8626v100/i2c.c
	$(CC) $(ALL_CFLAGS) -MMD -c -o $@ $<

%.o: %.c
	$(CC) $(ALL_CFLAGS) -MMD -c -o $@ $<

-include $(wildcard *.d)

.PHONY: all
