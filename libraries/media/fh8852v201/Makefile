# SPDX-License-Identifier: GPL-2.0-only
# The SDK's media libraries for FH8852V201, on the fh_media module
CC := $(CROSS_COMPILE)gcc
CFLAGS ?= -Os
COMMON := ../fh8626v100
ALL_CFLAGS := $(CFLAGS) -std=gnu99 -Wall -Wextra -fPIC -fvisibility=hidden \
	-D_FILE_OFFSET_BITS=64 -I. -I$(COMMON) -I$(COMMON)/dsp \
	-I../../include/fh8852v200 -I../../../kernel/fh8626v100

LIBS := libdsp.so libvmm.so libisp.so libispcore.so libmipi.so \
	libadvapi_isp.so libadvapi_md.so libadvapi_osd.so \
	libacw_mpi.so libadvapi.so libhd_rpc.so
libdsp-objs := dsp/vpss.o dsp/venc.o dsp/sets.o \
	common/dsp/sys.o common/dsp/h264.o common/dsp/jpeg.o \
	common/dsp/rc.o common/dsp/bgm.o
libvmm-objs := vmm/vmm.o
libisp-objs := isp/api.o isp/3a.o isp/regs.o isp/noise.o isp/blocks.o common/isp/3a/ae-controller.o \
	common/isp/3a/awb-controller.o common/isp/3a/isp-tuning.o
libispcore-objs := ispcore/ispcore.o
libmipi-objs := mipi/mipi.o
libadvapi_isp-objs := advapi/isp.o
libadvapi_isp-libs := libisp.so
libadvapi_md-objs := advapi/md.o
libadvapi_md-libs := libdsp.so
libadvapi_osd-objs := advapi/osd.o
libadvapi_osd-libs := libdsp.so
libacw_mpi-objs := acw/acw.o
libadvapi-objs := stub/stub.o
libhd_rpc-objs := rpc/hd.o

all: $(LIBS)

.SECONDARY:
.SECONDEXPANSION:
%.so: $$(%-objs) $$(%-libs)
	$(CC) -shared -Wl,-soname,$@ -Wl,-z,defs $(LDFLAGS) -o $@ $^ -lpthread -lm

common/%.o: $(COMMON)/%.c
	@mkdir -p $(@D)
	$(CC) $(ALL_CFLAGS) -MMD -c -o $@ $<

%.o: %.c
	$(CC) $(ALL_CFLAGS) -MMD -c -o $@ $<

-include $(wildcard */*.d */*/*.d)

.PHONY: all
