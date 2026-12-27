viulld_info:=$(shell git log -1 ./ |grep commit 2>/dev/null)
EXTRA_CFLAGS += -DVIU_LLD_VER='"$(viulld_info)"'
mc-viu-y +=viu_util.o viu_reg.o viu_tp2828.o viu_proc.o viu_lld_interface.o viu_probe.o
obj-$(CONFIG_VIDEO_MOLCHIP_VIU) += mc-viu.o