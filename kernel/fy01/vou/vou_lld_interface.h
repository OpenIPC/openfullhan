#ifndef _VOU_LLD_INTERFACE_H_
#define _VOU_LLD_INTERFACE_H_

#include "vou_interface.h"
#if defined(__KERNEL__)
#include "mc_vou.h"
#else
#include "vou_stub.h"
#endif

vou_error_type_e vou_init(struct platform_device *pdev);
vou_error_type_e vou_cmd(struct platform_device *pdev, vou_cmd_e cmd, void *arg);
vou_error_type_e vou_deinit(struct platform_device *pdev);
void vou_restart(struct platform_device *pdev, vou_dev_idx_e devId);

#endif
