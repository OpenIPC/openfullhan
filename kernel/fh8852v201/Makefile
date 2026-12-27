# SPDX-License-Identifier: GPL-2.0-only
ifneq ($(KERNELRELEASE),)
obj-m := fh_media.o
fh_media-y := core.o isp.o jpeg.o vpu.o
ccflags-y := -I$(src)/../fh8626v100
else
KDIR ?= /lib/modules/$(shell uname -r)/build

modules clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) $@

.PHONY: modules clean
endif
