/*
 * Copyright (C) 2019 MOLCHIP(Shanghai) Co., Ltd.
 * Author: Tiago Dong<tiago.dong@molchip.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 */

#ifndef __MC_VPPU_H__
#define __MC_VPPU_H__

#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/clk.h>
#include <linux/regmap.h>
#include <linux/mfd/syscon.h>
#include <linux/list.h>
#include <linux/err.h>
#include <linux/interrupt.h>
#include <linux/iommu.h>
#include <linux/device.h>
#include <linux/miscdevice.h>
#include <linux/firmware.h>
#include <linux/kobject.h>
#include <linux/fs.h>
#include <linux/sysfs.h>
#include <linux/proc_fs.h>
#include <linux/debugfs.h>
#include <linux/seq_file.h>
#include <linux/cdev.h>
#include <linux/uaccess.h>
#include <linux/sched.h>
#include <linux/sizes.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/of_platform.h>
#include <linux/of_reserved_mem.h>
#include <linux/types.h>
#include <linux/ktime.h>
#include <linux/time.h>
#include <linux/timekeeping.h>
#include <linux/delay.h>
#include <linux/notifier.h>
#include <linux/spinlock.h>
#include <linux/mm.h>
#include <linux/io.h>
#include <asm/mmu.h>
#include <asm/atomic.h>

#include <linux/mmu_context.h>

#include <linux/platform_device.h>

struct vppu_regs {
	struct regmap *vpu_apb_reg;
	void __iomem *vppu_cfg_base;
	void __iomem *vdma_apb_cfg_base;
	void __iomem *vdma_axi_cfg_base;
	struct clk *vpu_vppu_clk;
	struct clk *vpu_mux_vppu;
	struct clk *vpu_apb_vdma;
	struct clk *vpu_axi_vdma;
	int vppu_ch0_irq;
	int vppu_ch1_irq;
	int vdma_irq;
};

struct vppu_mem {
	void *vir_addr;
	dma_addr_t phy_addr;
};

struct mc_vppu {
	struct vppu_regs reg;
	struct device *dev;
	struct vppu_mem mem;
	struct dentry *vppu_debugfs_dir;
};

#endif /* __MC_VPPU_H__ */

