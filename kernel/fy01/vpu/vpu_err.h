/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __VPU_ERR_H__
#define __VPU_ERR_H__

/* What libmpi's callers get: the module's number is 7 (VPSS) */
#define VPU_ERR(code)		((int)(0xa0078000 | (code)))
#define ERR_GRP			VPU_ERR(0x01)
#define ERR_CHN			VPU_ERR(0x02)
#define ERR_PARAM		VPU_ERR(0x03)
#define ERR_EXIST		VPU_ERR(0x04)
#define ERR_UNEXIST		VPU_ERR(0x05)
#define ERR_NULL		VPU_ERR(0x06)
#define ERR_SUPPORT		VPU_ERR(0x08)
#define ERR_PERM		VPU_ERR(0x09)
#define ERR_NOMEM		VPU_ERR(0x0c)
#define ERR_NOBUF		VPU_ERR(0x0d)
#define ERR_EMPTY		VPU_ERR(0x0e)
#define ERR_BUSY		VPU_ERR(0x10)
#define ERR_BOUND		VPU_ERR(0x40)
#define ERR_UNBOUND		VPU_ERR(0x41)
#define ERR_WAIT_STOP		VPU_ERR(0x48)
#define ERR_CHN_OFF		VPU_ERR(0x49)
#define ERR_TIMEOUT		VPU_ERR(0x4b)
#define ERR_DESTROY		VPU_ERR(0x58)
#define ERR_WAIT_FRAME		VPU_ERR(0x5a)
#define ERR_STOPPED		VPU_ERR(0x5e)
#define ERR_STOP		VPU_ERR(0x5f)
#define ERR_SCALER		VPU_ERR(0x62)

/* The register level's own */
#define LLD_ERR(code)		((int)(0x80438000 | (code)))
#define LLD_ERR_PARAM		LLD_ERR(0x03)
#define LLD_ERR_SUPPORT		LLD_ERR(0x08)

#endif
