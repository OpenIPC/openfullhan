# The module is called vou, as in the SDK
vou-y := mc_vou.o vou_osal.o vou_interface.o vou_register_write.o example.o \
	 vou_lld_interface.o vou_ioctl.o vou_disp.o vou_queue.o vou_canvas.o vou_umap.o
obj-m += vou.o
ccflags-y += -I$(src)/../fybase -I$(src)/../sys -I$(src)/../fy_media -I$(src)/../mmz
