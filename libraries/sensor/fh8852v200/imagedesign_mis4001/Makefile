# SPDX-License-Identifier: GPL-3.0-only
#
# lib$(SENSOR).so for the FH885x V200 ISP. CC comes from the caller (the
# OpenIPC toolchain); the headers are the SDK's, in libraries/include.

SENSOR  := mis4001_mipi
FAMILY  := fh8852v200
INC     := ../../../include/$(FAMILY)
COMMON  := ../common

CFLAGS  += -O2 -fPIC -Wall -Werror -DISP -DARMLIB -DOS_LINUX \
	   -I$(INC) -I$(INC)/isp -I$(INC)/isp_ext -I$(INC)/mipi -I$(COMMON)
LDFLAGS += -shared -Wl,-soname,lib$(SENSOR).so

SRCS    := mis4001_mipi.c $(COMMON)/sensor_ops.c $(COMMON)/clock_ops.c

all: lib$(SENSOR).so

lib$(SENSOR).so: $(SRCS) mis4001_mipi.h
	$(CC) $(CFLAGS) $(SRCS) $(LDFLAGS) -o $@

clean:
	rm -f lib$(SENSOR).so

.PHONY: all clean
