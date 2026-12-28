#include "vou_lld_interface.h"

vou_error_type_e vou_init(struct platform_device *pdev)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	struct mc_vou_t *mc_vou = platform_get_drvdata(pdev);
	if ( !mc_vou ) {
		printe("%s: get drvdata failed!\n", __FUNCTION__);
		return VOU_ERR_INVALID_PARAM;
	}

	mutex_lock(&mc_vou->mutex);
	if ( mc_vou->ref_cnt == 0 ) {
		ret = vou_init_context(&mc_vou->context);
	}
	mc_vou->ref_cnt++;
	mutex_unlock(&mc_vou->mutex);
	return ret;
}

vou_error_type_e vou_cmd(struct platform_device *pdev, vou_cmd_e cmd, void *arg)
{
	struct mc_vou_t *mc_vou = platform_get_drvdata(pdev);
	if ( !mc_vou ) {
		printe("%s: get drvdata failed!\n", __FUNCTION__);
		return VOU_ERR_INVALID_PARAM;
	}

	return vou_cmd_context(&mc_vou->context, cmd, arg);
}

vou_error_type_e vou_deinit(struct platform_device *pdev)
{
	vou_error_type_e ret = VOU_ERR_NONE;
	struct mc_vou_t *mc_vou = platform_get_drvdata(pdev);
	if ( !mc_vou ) {
		printe("%s: get drvdata failed!\n", __FUNCTION__);
		return VOU_ERR_INVALID_PARAM;
	}

	mutex_lock(&mc_vou->mutex);
	if ( mc_vou->ref_cnt <= 0 ) {
		ret = VOU_ERR_INVALID_OPERATION;
	}
	else if ( --mc_vou->ref_cnt == 0 ) {
		ret = vou_deinit_context(&mc_vou->context);
	}
	mutex_unlock(&mc_vou->mutex);

	return ret;
}

// repair a device that has stopped after an error
void vou_restart(struct platform_device *pdev, vou_dev_idx_e devId)
{
	struct mc_vou_t *mc_vou = platform_get_drvdata(pdev);

	if ( mc_vou )
		vou_restart_context(&mc_vou->context, devId);
}
