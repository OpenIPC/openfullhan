#include "example.h"

static int _release_cb(vou_dev_idx_e devId, vou_layer_idx_e layerId, uint32_t uuid, void *priv_data)
{
	printf("|");
	return 0;
}

volatile uint32_t monitor;
volatile int count_down = 0;

static int _vsync_cb(vou_dev_idx_e devId, uint32_t updated[VOU_LAYER_NUM], void *priv_data)
{
//	int i;
//	for ( i = 0; i < VOU_LAYER_NUM; i++ ) {
//		if ( updated[i] )
//		printf("[%d][%d]%p/", devId, i, updated[i]);
//	}
	if ( devId == VOU_DEV_IDX_DHD ) {
		count_down--;
		printf(".");
	}
	else {
		printf("~");
		if ( updated[VOU_LAYER_V0] ) {
			monitor = updated[VOU_LAYER_V0];
			printf("v0 updated: %u\n", updated[VOU_LAYER_V0]);
		}
	}
	return 0;
}

static void _wait_vsync(int cnt)
{
	count_down = cnt;
	while ( count_down > 0 ) ;
	msleep(get_random_u32()%100);
}

image_buffer_t buffer[19] = {{
		.format = PIXEL_FORMAT_YUV_422SP,
		.compressed = 0,
		.phyAddr = {0x81000000, 0x82000000},
		.headerPhyAddr = {0x0, 0x0},
		.roi = {
			.x = 0,
			.y = 0,
			.w = 0,
			.h = 0,
		},
		.argb_extend_mode = 0,
		.argb_alpha0_mapping = 0,
		.argb_alpha1_mapping = 0,
		.argb_alpha_premultiplied = 0,
		.argb_pixel_alpha_eb = 0,
		.argb_pixel_alpha_range_255 = 0,
		.uuid = 1
}};

image_buffer_t ui = {
	.width = 255,
	.height = 257,
	.pitch = 256,
	.orig_height = 258,
	.format = PIXEL_FORMAT_RGBA8888,
	.compressed = 0,
	.phyAddr = {0x87000000, 0},
	.headerPhyAddr = {0x0, 0x0},
	.roi = {
		.x = 0,
		.y = 0,
		.w = 0,
		.h = 0,
	},
	.argb_extend_mode = 0,
	.argb_alpha0_mapping = 64,
	.argb_alpha1_mapping = 128,
	.argb_alpha_premultiplied = 0,
	.argb_pixel_alpha_eb = 1,
	.argb_pixel_alpha_range_255 = 0,
	.uuid = 1
};

image_buffer_t cur = {
	.width = 31,
	.height = 31,
	.pitch = 32,
	.orig_height = 32,
	.format = PIXEL_FORMAT_ARGB8888,
	.compressed = 0,
	.phyAddr = {0x83000000, 0},
	.headerPhyAddr = {0x0, 0x0},
	.roi = {
		.x = 0,
		.y = 0,
		.w = 32,
		.h = 32,
	},
	.argb_extend_mode = 0,
	.argb_alpha0_mapping = 0,
	.argb_alpha1_mapping = 0,
	.argb_alpha_premultiplied = 0,
	.argb_pixel_alpha_eb = 1,
	.argb_pixel_alpha_range_255 = 0,
	.uuid = 1
};

vou_register_cb_t cb = {
	.release_cb = _release_cb,
	.vsync_cb = _vsync_cb,
	.priv_data = NULL,
};

vou_intf_eb_t intf_eb = {
	.vga_if_eb = 1,
	.hdmi_if_eb = 1,
	.cvbs_if_eb = 1,
};

vou_dev_toggle_t dev_toggle = {
	.devId = VOU_DEV_IDX_DHD,
	.eb = 1,
};

vou_dev_output_info_t dhd_resolution = {
	.devId = VOU_DEV_IDX_DHD,
	.output_info = {
		.width = 1920,
		.height = 1080,
		.frame_rate = 60,
		.progressive = 1
	}
};

vou_dev_output_info_t pal = {
	.devId = VOU_DEV_IDX_DSD,
	.output_info = {
		.width = 720,
		.height = 576,
		.frame_rate = 50,
		.progressive = 0
	}
};

vou_video_layer_cfg_t dsd_v0 = {
	.devId = VOU_DEV_IDX_DSD,
	.layerId = VOU_LAYER_V0,
	.eb = 1,
	.rim_eb = 0,
	.rim_color_idx = 0
};

vou_display_buffer_t dsd_display_buffer = {
	.devId = VOU_DEV_IDX_DSD,
	.layerId = VOU_LAYER_V0,
	.buffer = &buffer[0],
};

vou_dev_layer_t dsd_refresh = {
	.devId = VOU_DEV_IDX_DSD,
	.layerId = VOU_LAYER_V0,
};

vou_dev_layer_t dhd_refresh = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = VOU_LAYER_V0,
};

vou_video_layer_cfg_t dhd_v1 = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = VOU_LAYER_V1,
	.eb = 1,
	.rim_eb = 0,
	.rim_color_idx = 0
};

vou_display_buffer_t display_buffer = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = VOU_LAYER_V0B00,
	.buffer = &buffer[0],
};

vou_gui_layer_cfg_t gui_cfg = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = VOU_LAYER_OSD,
	.eb = 1,
	.window = {
		.x = 128,
		.y = 128,
		.w = 256,
		.h = 256,
	},
};

vou_display_buffer_t gui_display_buffer = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = VOU_LAYER_OSD,
	.buffer = &ui,
};

vou_wbc_cfg_t wbc_info = {
	.devId = VOU_DEV_IDX_DHD,
	.src = VOU_WBC_SRC_BLENDED_YUV,
};

vou_display_buffer_t wbc_display_buffer = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = VOU_LAYER_WBC,
	.buffer = &buffer[17],
};

vou_yuv_csc_cfg_t csc = {
	.devId = VOU_DEV_IDX_DSD,
	.layerId = VOU_LAYER_V0,
	.eb = 1,
	.cm_param = {
		.brightness = 0,
		.uvSatvXContrs = 512,
		.hueSin = 32,
		.hueCos = -32,
		.sharpThr = {0, 0},
		.sharpK = {0, 0},
		.yContrastOffset = 0,
		.yContrastSlope = 16
	},
};

vou_galpha_info_t blending = {
	.devId = VOU_DEV_IDX_DHD,
	.img0_g_alpha = 1,
	.img1_g_alpha = 2,
	.osd_g_alpha = 3,
	.hc_g_alpha = 4,
	.img0_on_top = 1,
};

vou_dev_layer_t dhd_osd_refresh = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = VOU_LAYER_OSD,
};

vou_testmode_info_t test = {
	.devId = VOU_DEV_IDX_DHD,
	.test_mode_eb = 1,
	.test_mode = TEST_MODE_COLOR_BLOCK,
	.blk_w = 24,
	.blk_h = 24,
};

vou_graymode_info_t gray = {
	.devId = VOU_DEV_IDX_DHD,
	.gray_mode_eb = 1,
};

vou_bg_color_cfg_t bg = {
	.devId = VOU_DEV_IDX_DHD,
	.video_yuv = {
		.y = 128,
		.u = 0,
		.v = 0
	},
	.blend_rgb = {
		.r = 128,
		.g = 128,
		.b = 128
	}
};

vou_rim_cfg_t rim = {
	.devId = VOU_DEV_IDX_DHD,
	.rim_info = {
		.width = RIM_WIDTH_4PIXEL,
		.color = {{
			.y = 128,
			.u = 128,
			.v = 0
		}, {
			.y = 128,
			.u = 0,
			.v = 128
		}}
	}
};

vou_gui_layer_cfg_t hc_cfg = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = VOU_LAYER_HC,
	.eb = 1,
	.window = {
		.x = 0,
		.y = 0,
		.w = 32,
		.h = 32,
	},
};

vou_display_buffer_t hc_display_buffer = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = VOU_LAYER_HC,
	.buffer = &cur,
};

vou_cursor_pos_t hc_pos = {
	.devId = VOU_DEV_IDX_DHD,
	.position = {
		.x = 0,
		.y = 0,
	},
};

vou_zoom_info_t zoom = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = VOU_LAYER_V0B33,
};

vou_zoom_info_t osd_zoom = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = VOU_LAYER_OSD,
	.roi = {
		.x = 0,
		.y = 0,
		.w = 100,
		.h = 100,
	},
};

vou_zoom_info_t hc_zoom = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = VOU_LAYER_HC,
	.roi = {
		.x = 0,
		.y = 0,
		.w = 16,
		.h = 16,
	},
};

vou_zoom_info_t dsd_zoom = {
	.devId = VOU_DEV_IDX_DSD,
	.layerId = VOU_LAYER_V0,
};

vou_dev_layer_t zoom_refresh = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = VOU_LAYER_V0B33,
};

vou_video_layer_cfg_t v0blkx_on = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = 0,
	.eb = 1,
	.rim_eb = 1,
	.rim_color_idx = 0
};

vou_video_layer_cfg_t v0blkx_off = {
	.devId = VOU_DEV_IDX_DHD,
	.layerId = 0,
	.eb = 0,
};

vou_hdmi_audio_info_t audio = {
	.rate = HDMI_AUDIO_SAMPLE_RATE_48K,
};

static vou_error_type_e _display_image(struct platform_device *pdev, vou_display_buffer_t *display)
{
	vou_error_type_e ret;
	static uint32_t cnt = 1;
	display->buffer->uuid = cnt++;
	ret = vou_cmd(pdev, VOU_CMD_DISPLAY_IMAGE, display);
	return ret;
}

static void _fit_layer_display_image(struct platform_device *pdev, vou_dev_idx_e devId, vou_layer_idx_e layerId, uint16_t width, uint16_t height, image_buffer_t *buffer, uint8_t progressive)
{
	vou_error_type_e ret;
again:
	switch ( get_random_u32() % 3 ) {
		case 0: // full buffer size
			buffer->width = width;
			buffer->pitch = ALIGN_TO(buffer->width, 8);
			buffer->height = height;
			buffer->roi.w = buffer->roi.h = 0;
			break;
		case 1: // full buffer, random roi
			buffer->width = width;
			buffer->pitch = ALIGN_TO(width, 8);
			buffer->height = height;

			buffer->roi.w = get_random_u32() % width;
			if ( buffer->roi.w * 4 < width )
				buffer->roi.w = (width + 3) / 4;
			buffer->roi.w = ALIGN_TO(buffer->roi.w, 2);

			buffer->roi.h = get_random_u32() % height;
			if ( buffer->roi.h * 4 < height )
				buffer->roi.h = (height + 3) / 4;
			buffer->roi.h = ALIGN_TO(buffer->roi.h, 2);

			break;
		case 2: // random buffer size
			buffer->width = get_random_u32() % width;
			if ( buffer->width * 4 < width )
				buffer->width = (width + 3) / 4;
			buffer->width = ALIGN_TO(buffer->width, 2);

			buffer->pitch = ALIGN_TO(buffer->width, 8);

			buffer->height = get_random_u32() % height;
			if ( buffer->height * 4 < height )
				buffer->height = (height + 3) / 4;
			buffer->height = ALIGN_TO(buffer->height, 2);

			buffer->roi.w = buffer->roi.h = 0;
			break;
		default:
			break;
	}

	switch ( get_random_u32() % 4 ) {
		case 0:
			buffer->format = PIXEL_FORMAT_YUV_422SP;
			break;
		case 1:
			buffer->format = PIXEL_FORMAT_YVU_422SP;
			break;
		case 2:
			buffer->format = PIXEL_FORMAT_YUV_420SP;
			break;
		case 3:
			buffer->format = PIXEL_FORMAT_YVU_420SP;
			break;
		default:
			break;
	}

	buffer->uuid = get_random_u32();

	display_buffer.devId = devId;
	display_buffer.layerId = layerId;
	display_buffer.buffer = buffer;

	ret = _display_image(pdev, &display_buffer);
	if ( !progressive &&
			(ret == VOU_ERR_INVALID_LAYER_ALIGN ||
			 ret == VOU_ERR_INVALID_BUF_ALIGN) )
		goto again;

	ASSERT( ret == VOU_ERR_NONE );
}

static void test_size(struct platform_device *pdev, uint16_t width, uint16_t height, uint8_t progressive, uint32_t frame_rate)
{
	int i, j;
	int ret;
	int x, y, w, h, idx;
	int need_dsd_zoom = 0;

	for ( i = 0; i < ARRAY_SIZE(buffer); i++ ) {
		buffer[i] = buffer[0];
		buffer[i].phyAddr[0] += i * 0x10000;
		buffer[i].phyAddr[1] += i * 0x10000;
		buffer[i].width = ALIGN_DOWN_TO(width / 4, 4);
		buffer[i].pitch = ALIGN_TO(width / 4, 8);
		buffer[i].height = ALIGN_DOWN_TO(height / 4, 4);
		buffer[i].roi.w = buffer[i].roi.h = 0;
	}

	printk("----------------select size %d/%d/%d/%d------------------------\n",
			width, height, progressive, frame_rate);
	dhd_resolution.output_info.width = width;
	dhd_resolution.output_info.height = height;
	dhd_resolution.output_info.progressive = progressive;
	dhd_resolution.output_info.frame_rate = frame_rate;

	vou_init(pdev);

	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_REGISTER_CALLBACKS, &cb)));

	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_ENABLE, NULL)));

	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_BG_COLOR, &bg)));

	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_RIM_INFO, &rim)));

	ASSERT(0 == (ret = vou_cmd(pdev,  VOU_CMD_TOGGLE_VO_INTF, &intf_eb)));

	dev_toggle.eb = true;
	dev_toggle.devId = VOU_DEV_IDX_DHD;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_DEV_OUTPUT_INFO, &dhd_resolution)));
	ASSERT(0 == (ret = vou_cmd(pdev,  VOU_CMD_TOGGLE_DEV, &dev_toggle)));

#ifdef MINICODE // add _wait_vsync(1) before every api call starting here after dhd toggled on, since MINICODE has no sync method
#define vou_cmd(a,b,c) ({ _wait_vsync(1); vou_cmd(a,b,c); })
#endif

	dev_toggle.devId = VOU_DEV_IDX_DSD;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_DEV_OUTPUT_INFO, &pal)));
	ASSERT(0 == (ret = vou_cmd(pdev,  VOU_CMD_TOGGLE_DEV, &dev_toggle)));

	dsd_v0.window.w = ALIGN_DOWN_TO(width / 4, 4);
	if ( dsd_v0.window.w > pal.output_info.width ) {
		dsd_v0.window.w = pal.output_info.width;
		need_dsd_zoom = 1;
	}
	dsd_v0.window.h = ALIGN_DOWN_TO(height / 4, 4);
	if ( dsd_v0.window.h > pal.output_info.height ) {
		dsd_v0.window.h = pal.output_info.height;
		need_dsd_zoom = 1;
	}
	dsd_v0.window.x = ALIGN_DOWN_TO((pal.output_info.width - dsd_v0.window.w ) / 2, 2);
	dsd_v0.window.y = ALIGN_DOWN_TO((pal.output_info.height - dsd_v0.window.h ) / 2, 2);
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_VIDEO_LAYER_INFO, &dsd_v0)));

	if ( need_dsd_zoom ) { // for 4K: dsd layer = 720x540(frame = 720x576), buffer = 960x540
		dsd_zoom.roi.x = 0;
		dsd_zoom.roi.y = 0;
		dsd_zoom.roi.w = dsd_v0.window.w;
		dsd_zoom.roi.h = dsd_v0.window.h;
		ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_EXTRA_SET_ZOOM_INFO, &dsd_zoom)));
	}

	ASSERT(0 == (ret = _display_image(pdev, &dsd_display_buffer)));

	_wait_vsync(60);

	csc.eb = 1;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_VIDEO_LAYER_CSC, &csc)));

	for ( i = VOU_LAYER_V0B00; i <= VOU_LAYER_V0B33; i++ ) {
		v0blkx_on.layerId = i;
		v0blkx_on.window.w = ALIGN_DOWN_TO(width / 4, 4);
		v0blkx_on.window.h = ALIGN_DOWN_TO(height / 4, 4);
		v0blkx_on.window.x = ALIGN_DOWN_TO(( ( i - VOU_LAYER_V0B00 ) % 4 ) * width / 4, 2);
		v0blkx_on.window.y = ALIGN_DOWN_TO(( ( i - VOU_LAYER_V0B00 ) / 4 ) * height / 4, 2);
		printk("{%d}region[%d,%d,%d,%d]\n", i, v0blkx_on.window.x, v0blkx_on.window.y, v0blkx_on.window.w, v0blkx_on.window.h);
		ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_VIDEO_LAYER_INFO, &v0blkx_on)));
	}

	dhd_v1.window.w = ALIGN_DOWN_TO(width / 4, 4);
	dhd_v1.window.h = ALIGN_DOWN_TO(height / 4, 4);
	dhd_v1.window.x = ALIGN_DOWN_TO((width - dhd_v1.window.w ) / 2, 2);
	dhd_v1.window.y = ALIGN_DOWN_TO((height - dhd_v1.window.h ) / 2, 2);
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_VIDEO_LAYER_INFO, &dhd_v1)));

	for ( i = VOU_LAYER_V0B00; i <= VOU_LAYER_V0B33; i++ ) {
		display_buffer.buffer = &buffer[i];
		display_buffer.layerId = i;
		ASSERT(0 == (ret = _display_image(pdev, &display_buffer)));
		printk("send %p to layer=%d!\n", &buffer[i], i);
	}

	for ( i = 0; i < 10; i++ ) {
		rim.rim_info.color[0].y = i*10;
		rim.rim_info.color[0].y = 255-i*10;
		ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_RIM_INFO, &rim)));
		for ( j = VOU_LAYER_V0B00; j <= VOU_LAYER_V0B33; j++ ) {
			dhd_refresh.layerId = j;
			ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_REFRESH_LAYER, &dhd_refresh)));
		}
	}

	_wait_vsync(60);

	for ( i = 100 ; i >= 25; i-- ) {
		zoom.roi.w = ALIGN_TO(ALIGN_DOWN_TO(width / 4, 4) * i / 100, 4);
		zoom.roi.h = ALIGN_TO(ALIGN_DOWN_TO(height / 4, 4) * i / 100, 4);
		ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_EXTRA_SET_ZOOM_INFO, &zoom)));
		ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_REFRESH_LAYER, &zoom_refresh)));
	}

	hc_cfg.eb = 1;
	cur.roi.w = cur.roi.h = 0;
	hc_cfg.window.w = hc_cfg.window.h = 31; // reset for 2nd round
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_GUI_LAYER_INFO, &hc_cfg)));

	ASSERT(0 == (ret = _display_image(pdev, &hc_display_buffer)));

	_wait_vsync(30);

	hc_cfg.window.w = 30;
	hc_cfg.window.h = 30;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_GUI_LAYER_INFO, &hc_cfg)));

	cur.roi.w = cur.roi.h = 30;
	ASSERT(0 == (ret = _display_image(pdev, &hc_display_buffer)));

	_wait_vsync(30);

	hc_cfg.window.w = 15;
	hc_cfg.window.h = 15;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_GUI_LAYER_INFO, &hc_cfg)));

	hc_zoom.roi.w = hc_zoom.roi.h = 15; // override hc layer roi
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_EXTRA_SET_ZOOM_INFO, &hc_zoom)));

	for ( i = 1; i <= 100 ; i ++ ) {
		hc_pos.position.x = i * width / 100;
		hc_pos.position.y = i * height / 100;
		ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_EXTRA_SET_CURSOR_POS, &hc_pos)));
	}

	buffer[16] = buffer[0];
	buffer[16].phyAddr[0] = 0x81800000;
	buffer[16].phyAddr[1] = 0x82800000;
	display_buffer.layerId = VOU_LAYER_V0B30;
	display_buffer.buffer = &buffer[16];
	ASSERT(0 == (ret = _display_image(pdev, &display_buffer)));

	display_buffer.layerId = VOU_LAYER_V1;
	display_buffer.buffer = &buffer[16];
	ASSERT(0 == (ret = _display_image(pdev, &display_buffer)));

	for ( i = 0; i < 10; i++ ) {
		dsd_display_buffer.buffer = &buffer[i+1];
		ASSERT(0 == (ret = _display_image(pdev, &dsd_display_buffer)));
		printk("example dsd send display [cnt=%d]%p!\n", i, &buffer[i+1]);
		while ( monitor != buffer[i+1].uuid ) {
			msleep(5);
		};
	}

	csc.eb = 0;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_VIDEO_LAYER_CSC, &csc)));

	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_REFRESH_LAYER, &dsd_refresh)));

	_wait_vsync(50);

	for ( i = VOU_LAYER_V0B00; i <= VOU_LAYER_V0B13; i++ ) {
		display_buffer.buffer = &buffer[i+8];
		display_buffer.layerId = i;
		ASSERT(0 == (ret = _display_image(pdev, &display_buffer)));

		v0blkx_off.layerId = i;
		ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_VIDEO_LAYER_INFO, &v0blkx_off)));
	}

	_wait_vsync(50);

	zoom.roi.w = zoom.roi.h = 0;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_EXTRA_SET_ZOOM_INFO, &zoom)));
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_REFRESH_LAYER, &zoom_refresh)));

	wbc_info.window.x = wbc_info.window.y = 0;
	wbc_info.window.w = ALIGN_DOWN_TO(width / 4, 4) * 2;
	wbc_info.window.h = ALIGN_DOWN_TO(height / 4, 4) * 2;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_WBC_INFO, &wbc_info)));

	wbc_display_buffer.buffer = &buffer[17];
	ASSERT(0 == (ret = _display_image(pdev, &wbc_display_buffer)));

	wbc_display_buffer.buffer = &buffer[18];
	ASSERT(0 == (ret = _display_image(pdev, &wbc_display_buffer)));

	dsd_display_buffer.buffer = &buffer[17];
	ASSERT(0 == (ret = _display_image(pdev, &dsd_display_buffer)));

	_wait_vsync(60);

	dev_toggle.devId = VOU_DEV_IDX_DSD;
	dev_toggle.eb = 0;
	ASSERT(0 == (ret = vou_cmd(pdev,  VOU_CMD_TOGGLE_DEV, &dev_toggle)));

	dev_toggle.eb = 1;
	ASSERT(0 == (ret = vou_cmd(pdev,  VOU_CMD_TOGGLE_DEV, &dev_toggle)));

	gui_cfg.eb = 1;
	gui_cfg.window.w = ui.width;
	gui_cfg.window.h = ui.height;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_GUI_LAYER_INFO, &gui_cfg)));

	ui.roi.w = ui.roi.h = 0;
	ASSERT(0 == (ret = _display_image(pdev, &gui_display_buffer)));

	_wait_vsync(30);

	ui.roi.x = ui.roi.y = 16;
	gui_cfg.window.w = gui_cfg.window.h = 200;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_GUI_LAYER_INFO, &gui_cfg)));

	ui.roi.w = ui.roi.h = 200;
	ASSERT(0 == (ret = _display_image(pdev, &gui_display_buffer)));

	_wait_vsync(30);

	gui_cfg.window.w = gui_cfg.window.h = 100;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_GUI_LAYER_INFO, &gui_cfg)));
	osd_zoom.roi.w = osd_zoom.roi.h = 100;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_EXTRA_SET_ZOOM_INFO, &osd_zoom)));

	ASSERT(0 == (ret = _display_image(pdev, &gui_display_buffer)));

	_wait_vsync(30);

	printk("start random block!\n");

	for ( i = 0; i < 4; i++ ) {
		bool sent[16] = {};
		for ( j = VOU_LAYER_V0B00; j <= VOU_LAYER_V1; j++ ) {
			if ( j == VOU_LAYER_V0 )
				continue;
			v0blkx_off.layerId = j;
			ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_VIDEO_LAYER_INFO, &v0blkx_off)));
		}

		w = ALIGN_DOWN_TO(16 + get_random_u32() % ( width * 3 / 4 ), 2);
		h = ALIGN_DOWN_TO(16 + get_random_u32() % ( height * 3 / 4 ), 2);
		switch ( i % 4 ) {
			case 0:
				idx = VOU_LAYER_V0B00;
				x = 0;
				y = 0;
				break;
			case 1:
				idx = VOU_LAYER_V0B03;
				x = width - w;
				y = 0;
				break;
			case 2:
				idx = VOU_LAYER_V0B33;
				x = width - w;
				y = height - h;
				break;
			case 3:
				idx = VOU_LAYER_V0B30;
				x = 0;
				y = height - h;
				break;
			default:
				break;
		}
		v0blkx_on.window.x = x;
		v0blkx_on.window.y = y;
		v0blkx_on.window.w = w;
		v0blkx_on.window.h = h;
		v0blkx_on.layerId = idx;
		printk("{%d}main region[%d,%d,%d,%d]\n", idx, v0blkx_on.window.x, v0blkx_on.window.y, v0blkx_on.window.w, v0blkx_on.window.h);
		ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_VIDEO_LAYER_INFO, &v0blkx_on)));

		_fit_layer_display_image(pdev, VOU_DEV_IDX_DHD, idx, w, h, &buffer[idx], progressive);

		sent[idx] = 1;
		for ( j = 0; j < 100; j++ ) {
			int idxs = j % 16;
			if ( sent[idxs] )
				continue;
			v0blkx_on.window.x = ALIGN_DOWN_TO(get_random_u32() % ( width * 3 / 4 ), 2);
			v0blkx_on.window.y = ALIGN_DOWN_TO(get_random_u32() % ( height * 3 / 4 ), 2);
			v0blkx_on.window.w = ALIGN_DOWN_TO(width / 4, 2);
			v0blkx_on.window.h = ALIGN_DOWN_TO(height / 4, 2);
			v0blkx_on.layerId = idxs;
			if ( VOU_ERR_NONE == vou_cmd(pdev, VOU_CMD_SET_VIDEO_LAYER_INFO, &v0blkx_on)) {
				printk("{%d}sub region[%d,%d,%d,%d]\n", idxs, v0blkx_on.window.x, v0blkx_on.window.y, v0blkx_on.window.w, v0blkx_on.window.h);
				sent[idxs] = 1;
				_fit_layer_display_image(pdev, VOU_DEV_IDX_DHD, idxs, v0blkx_on.window.w, v0blkx_on.window.h, &buffer[idxs], progressive);
			}
		}
		msleep(100);
	}
	printk("stop random block!\n");

	gray.gray_mode_eb = 1;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_GRAYMODE_INFO, &gray)));

	_wait_vsync(30);

	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_GALPHA_INFO, &blending)));
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_REFRESH_LAYER, &dhd_osd_refresh)));

	_wait_vsync(30);

	test.test_mode_eb = 1;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_TESTMODE_INFO, &test)));

	_wait_vsync(30);

	gray.gray_mode_eb = 0;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_GRAYMODE_INFO, &gray)));

	_wait_vsync(30);

	test.test_mode_eb = 0;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_TESTMODE_INFO, &test)));

	_wait_vsync(30);

	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_HDMI_AUTO_SAMPLE_RATE, &audio)));

	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_DISABLE, NULL)));

	vou_deinit(pdev);
}

typedef struct {
	uint32_t w;
	uint32_t h;
	uint32_t p;
	uint32_t r;
} supported_sizes_t;

supported_sizes_t _sizes_table[] = {
	{640,   480,   1,   60},
	{720,   480,   1,   60},
	{720,   576,   1,   50},
	{1024,  768,   1,   60},
	{1280,  720,   1,   60},
	{1280, 1024,   1,   60},
	{1920,  1080,  0,   60},
	{1920,  1080,  1,   60},
	{3840,  2160,  1,   30},
};

void example(struct platform_device *pdev)
{
	int i;
	for ( i = 0; i < ARRAY_SIZE(_sizes_table); i++ ) {
		supported_sizes_t *p = &_sizes_table[i];
		test_size(pdev, p->w, p->h, p->p, p->r);
	}
}

void testp(struct platform_device *pdev)
{
	vou_error_type_e ret;

	vou_init(pdev);

	vou_cmd(pdev, VOU_CMD_ENABLE, NULL);

	dhd_resolution.output_info.width = 1920;
	dhd_resolution.output_info.height = 1080;
	dhd_resolution.output_info.progressive = 1;
	dhd_resolution.output_info.frame_rate = 60;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_DEV_OUTPUT_INFO, &dhd_resolution)));

	dev_toggle.eb = true;
	dev_toggle.devId = VOU_DEV_IDX_DHD;
	ASSERT(0 == (ret = vou_cmd(pdev,  VOU_CMD_TOGGLE_DEV, &dev_toggle)));

	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_DEV_OUTPUT_INFO, &pal)));

	dev_toggle.devId = VOU_DEV_IDX_DSD;
	ASSERT(0 == (ret = vou_cmd(pdev,  VOU_CMD_TOGGLE_DEV, &dev_toggle)));

	test.blk_w = test.blk_h = 120;
	test.devId = VOU_DEV_IDX_DHD;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_TESTMODE_INFO, &test)));

	test.blk_w = test.blk_h = 144;
	test.devId = VOU_DEV_IDX_DSD;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_TESTMODE_INFO, &test)));
}

void testp4k(struct platform_device *pdev)
{
	vou_error_type_e ret;

	vou_init(pdev);

	vou_cmd(pdev, VOU_CMD_ENABLE, NULL);

	dhd_resolution.output_info.width = 3840;
	dhd_resolution.output_info.height = 2160;
	dhd_resolution.output_info.progressive = 1;
	dhd_resolution.output_info.frame_rate = 30;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_DEV_OUTPUT_INFO, &dhd_resolution)));

	dev_toggle.eb = true;
	dev_toggle.devId = VOU_DEV_IDX_DHD;
	ASSERT(0 == (ret = vou_cmd(pdev,  VOU_CMD_TOGGLE_DEV, &dev_toggle)));

	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_DEV_OUTPUT_INFO, &pal)));

	dev_toggle.devId = VOU_DEV_IDX_DSD;
	ASSERT(0 == (ret = vou_cmd(pdev,  VOU_CMD_TOGGLE_DEV, &dev_toggle)));

	test.blk_w = test.blk_h = 120;
	test.devId = VOU_DEV_IDX_DHD;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_TESTMODE_INFO, &test)));

	test.blk_w = test.blk_h = 144;
	test.devId = VOU_DEV_IDX_DSD;
	ASSERT(0 == (ret = vou_cmd(pdev, VOU_CMD_SET_TESTMODE_INFO, &test)));
}
