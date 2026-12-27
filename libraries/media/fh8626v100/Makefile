# SPDX-License-Identifier: GPL-2.0-only
# The SDK's media libraries for FH8626V100, on the fh_media module
CC := $(CROSS_COMPILE)gcc
CFLAGS ?= -Os
ALL_CFLAGS := $(CFLAGS) -std=gnu99 -Wall -Wextra -fPIC -fvisibility=hidden \
	-D_FILE_OFFSET_BITS=64 -I. -I../../include/fh8852v100 \
	-I../../../kernel/fh8626v100

LIBS := libdsp.so libisp.so libispcore.so libmipi.so libvmm.so libadvapi.so \
	libacw_mpi.so
libdsp-objs := dsp/sys.o dsp/vpss.o dsp/venc.o dsp/h264.o dsp/jpeg.o dsp/rc.o \
	dsp/bgm.o
libisp-objs := isp/api.o isp/3a.o isp/regs.o isp/3a/ae-controller.o \
	isp/3a/awb-controller.o isp/3a/isp-tuning.o isp/3a/motion.o
libispcore-objs := ispcore/ispcore.o
libmipi-objs := mipi/mipi.o
libvmm-objs := vmm/vmm.o
libadvapi-objs := advapi/isp.o advapi/md.o advapi/osd.o
libacw_mpi-objs := acw/acw.o
libadvapi-libs := libisp.so

all: $(LIBS)

.SECONDARY:
.SECONDEXPANSION:
%.so: $$(%-objs) $$(%-libs)
	$(CC) -shared -Wl,-soname,$@ -Wl,-z,defs $(LDFLAGS) -o $@ $^ -lpthread -lm

%.o: %.c
	$(CC) $(ALL_CFLAGS) -MMD -c -o $@ $<

clean:
	rm -f $(LIBS) */*.o */*.d */*/*.o */*/*.d

-include $(wildcard */*.d */*/*.d)

.PHONY: all clean
