# SPDX-License-Identifier: GPL-2.0-only
ifneq ($(KERNELRELEASE),)
obj-m := fh_media.o
fh_media-y := arc.o audio.o bgm.o core.o enc.o isp.o jpeg.o proc.o veu_job.o vpu.o
ccflags-y := -I$(src)/../fh8626v100
else
KDIR ?= /lib/modules/$(shell uname -r)/build

modules clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) $@

.PHONY: modules clean
endif
