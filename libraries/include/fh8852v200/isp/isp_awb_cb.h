/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Coming between the white balance and the picture, as libispcore of the
 * FH885xV200 SDK has it
 *
 * Copyright (C) 2026 OpenIPC
 */
#ifndef ISP_AWB_CB_H
#define ISP_AWB_CB_H

#include "isp/isp_common.h"

struct awb_callback {
	void (*set_config)(void);
	/* What the automatic white balance has found, for the next picture */
	void (*set_gain)(ISP_AWB_GAIN *gain);
	void (*get_gain)(ISP_AWB_GAIN *gain);
};

FH_SINT32 awb_registerCallback(const struct awb_callback *callback);

/* The ones there from the start: set_gain is to end with this one */
void mockCb_setWbCfg(void);
void mockCb_setWbGain(ISP_AWB_GAIN *gain);
void mockCb_getWbGain(ISP_AWB_GAIN *gain);

#endif
