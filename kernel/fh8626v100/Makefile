# SPDX-License-Identifier: GPL-2.0-only
ifneq ($(KERNELRELEASE),)
obj-m := fh_media.o fh_audio.o
fh_media-y := core.o bgm.o enc.o isp.o jpeg.o proc.o vpu.o
fh_audio-y := audio.o
else
KDIR ?= /lib/modules/$(shell uname -r)/build

modules clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) $@

.PHONY: modules clean
endif
