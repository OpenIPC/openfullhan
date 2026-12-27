// SPDX-License-Identifier: GPL-2.0-only
/*
 * FH_VENC_*: the encoder's channels and their streams
 *
 * Copyright (C) 2026 OpenIPC
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "dsp.h"
#include "map.h"
#include "sets.h"

/* What a channel keeps when nobody takes its stream */
#define MAX_PACKETS	12
#define MAX_QUEUED	(1536 * 1024)
/* The order count has 16 bits, and tells the kept picture by them */
#define MAX_GOP		16384

struct packet {
	struct packet *next;
	FH_VENC_STREAM stream;
	unsigned int serial;
	size_t size;
	uint8_t data[];
};

struct venc_chn {
	bool created;
	bool configured;
	bool started;
	FH_VENC_CHN_CAP cap;
	FH_VENC_CHN_CONFIG cfg;

	/* Picture by picture, under the channel's lock */
	pthread_mutex_t lock;
	int fd;
	FH_VENC_TYPE type;	/* the engine is open for */
	unsigned int flags;
	bool smart;
	bool cavlc;
	uint8_t *map;
	size_t map_size;
	struct h264_seq seq;
	struct rc rc;
	struct jpeg_rc jpeg;
	bool want_idr;
	unsigned int gop_pos;
	/* The background the last IDR picture is of, 0 for none */
	unsigned int background;

	/* Under the streams' lock */
	struct packet *head, **tail;
	struct packet *taken;
	unsigned int packets;
	size_t queued;
};

static struct {
	pthread_mutex_t lock;
	pthread_cond_t cond;
	unsigned int serial;
	struct venc_chn chn[NUM_VENC];
} venc = {
	.lock = PTHREAD_MUTEX_INITIALIZER,
	.cond = PTHREAD_COND_INITIALIZER,
	.chn = {
		[0 ... NUM_VENC - 1] = {
			.lock = PTHREAD_MUTEX_INITIALIZER,
			.fd = -1,
		},
	},
};

static bool is_h264(FH_VENC_TYPE type)
{
	return type == FH_NORMAL_H264 || type == FH_SMART_H264;
}

static bool is_h265(FH_VENC_TYPE type)
{
	return type == FH_NORMAL_H265 || type == FH_SMART_H265;
}

static bool is_jpeg(FH_VENC_TYPE type)
{
	return type == FH_JPEG || type == FH_MJPEG;
}

static bool is_smart(FH_VENC_TYPE type)
{
	return type == FH_SMART_H264 || type == FH_SMART_H265;
}

/* All four kinds begin alike */
static const FH_VENC_H26X_ATTR *h264_attr(const struct venc_chn *chn)
{
	return &chn->cfg.chn_attr.h264_attr;
}

static void venc_flush(struct venc_chn *chn)
{
	struct packet *pkt;

	pthread_mutex_lock(&venc.lock);
	while ((pkt = chn->head)) {
		chn->head = pkt->next;
		free(pkt);
	}
	chn->tail = &chn->head;
	chn->packets = 0;
	chn->queued = 0;
	pthread_mutex_unlock(&venc.lock);
}

static void venc_close(struct venc_chn *chn)
{
	if (chn->map)
		munmap(chn->map, chn->map_size);
	chn->map = NULL;
	if (chn->fd >= 0)
		close(chn->fd);
	chn->fd = -1;
}

static double venc_rate(const FH_FRAMERATE *rate)
{
	if (!rate->frame_count || !rate->frame_time)
		return 25;

	return (double)rate->frame_count / rate->frame_time;
}

static int or_default(int val, int other)
{
	return val > 0 && val <= 51 ? val : other;
}

static int venc_set_rc(struct venc_chn *chn, const FH_VENC_RC_ATTR *attr)
{
	struct rc_config rc = {
		.min_qp = { 10, 10 }, .max_qp = { 51, 51 }, .ip_delta = 2,
		.gop = h264_attr(chn)->i_frame_intterval,
	};
	const FH_H26X_CVBR_ATTR *cvbr = &attr->h264_cvbr;
	const FH_H26X_VBR_ATTR *vbr = &attr->h264_vbr;
	const FH_H26X_CBR_ATTR *cbr = &attr->h264_cbr;
	bool h265 = is_h265(chn->cfg.chn_attr.enc_type);
	const FH_FRAMERATE *rate;
	int qp;

	switch (attr->rc_type) {
	case FH_RC_H264_VBR:
	case FH_RC_H264_CBR:
	case FH_RC_H264_FIXQP:
	case FH_RC_H264_AVBR:
	case FH_RC_H264_CVBR:
	case FH_RC_H264_QVBR:
		if (h265)
			return PARAM_ERR;
		break;
	default:
		if (!h265)
			return PARAM_ERR;
	}

	switch (attr->rc_type) {
	case FH_RC_H264_FIXQP:
	case FH_RC_H265_FIXQP:
		rc.init_qp = or_default(attr->h264_fixqp.pqp, 30);
		qp = or_default(attr->h264_fixqp.iqp, rc.init_qp);
		rc.ip_delta = rc.init_qp - qp;
		rc.min_qp[0] = rc.min_qp[1] = 0;
		rate = &attr->h264_fixqp.FrameRate;
		break;
	case FH_RC_H264_CBR:
	case FH_RC_H265_CBR:
		rc.bitrate = cbr->bitrate;
		rc.init_qp = or_default(cbr->init_qp, 32);
		if (cbr->IP_QPDelta)
			rc.ip_delta = cbr->IP_QPDelta;
		rate = &cbr->FrameRate;
		break;
	case FH_RC_H264_VBR:
	case FH_RC_H265_VBR:
	case FH_RC_H264_AVBR:
	case FH_RC_H265_AVBR:
	case FH_RC_H264_QVBR:
	case FH_RC_H265_QVBR:
		rc.bitrate = vbr->bitrate;
		rc.vbr = true;
		rc.init_qp = or_default(vbr->init_qp, 32);
		rc.min_qp[0] = or_default(vbr->PminQP, 10);
		rc.max_qp[0] = or_default(vbr->PmaxQP, 51);
		rc.min_qp[1] = or_default(vbr->IminQP, 10);
		rc.max_qp[1] = or_default(vbr->ImaxQP, 51);
		if (vbr->IP_QPDelta)
			rc.ip_delta = vbr->IP_QPDelta;
		rate = &vbr->FrameRate;
		break;
	case FH_RC_H264_CVBR:
	case FH_RC_H265_CVBR:
		rc.bitrate = cvbr->ltbitrate ? cvbr->ltbitrate :
					       cvbr->stbitrate;
		rc.vbr = true;
		rc.init_qp = or_default(cvbr->init_qp, 32);
		rc.min_qp[0] = or_default(cvbr->PminQP, 10);
		rc.max_qp[0] = or_default(cvbr->PmaxQP, 51);
		rc.min_qp[1] = or_default(cvbr->IminQP, 10);
		rc.max_qp[1] = or_default(cvbr->ImaxQP, 51);
		if (cvbr->IP_QPDelta)
			rc.ip_delta = cvbr->IP_QPDelta;
		rate = &cvbr->FrameRate;
		break;
	default:
		return NOT_SUPPORT;
	}
	if (attr->rc_type != FH_RC_H264_FIXQP &&
	    attr->rc_type != FH_RC_H265_FIXQP && !rc.bitrate)
		return PARAM_ERR;
	if (rc.min_qp[0] > rc.max_qp[0] || rc.min_qp[1] > rc.max_qp[1])
		return PARAM_ERR;

	rc.fps = venc_rate(rate);
	rc_configure(&chn->rc, &rc);
	chn->cfg.rc_attr = *attr;
	chn->seq.fps_num = rate->frame_count ? rate->frame_count : 25;
	chn->seq.fps_den = rate->frame_time ? rate->frame_time : 1;

	return RETURN_OK;
}

static int jpeg_qp(FH_UINT32 qp)
{
	return qp > JPEG_MAX_QP ? JPEG_MAX_QP : (int)qp;
}

static int venc_set_jpeg(struct venc_chn *chn, const FH_VENC_RC_ATTR *attr)
{
	const FH_MJPEG_VBR_ATTR *vbr = &attr->mjpeg_vbr;
	struct jpeg_rc rc = { .fps = 25, .max_qp = JPEG_MAX_QP };

	/* A single picture has a QP, and no rate */
	if (chn->cfg.chn_attr.enc_type == FH_JPEG) {
		rc.qp = jpeg_qp(chn->cfg.chn_attr.jpeg_attr.qp);
		chn->jpeg = rc;
		return RETURN_OK;
	}

	switch (attr->rc_type) {
	case FH_RC_MJPEG_FIXQP:
		rc.qp = jpeg_qp(attr->mjpeg_fixqp.qp);
		break;
	case FH_RC_MJPEG_CBR:
		rc.qp = jpeg_qp(attr->mjpeg_cbr.initqp);
		rc.bitrate = attr->mjpeg_cbr.bitrate;
		rc.fps = venc_rate(&attr->mjpeg_cbr.FrameRate);
		break;
	case FH_RC_MJPEG_VBR:
		rc.qp = jpeg_qp(vbr->initqp);
		rc.bitrate = vbr->bitrate;
		rc.min_qp = jpeg_qp(vbr->minqp);
		rc.max_qp = jpeg_qp(vbr->maxqp);
		rc.fps = venc_rate(&vbr->FrameRate);
		break;
	default:
		return NOT_SUPPORT;
	}
	if ((attr->rc_type != FH_RC_MJPEG_FIXQP && !rc.bitrate) ||
	    rc.min_qp > rc.max_qp)
		return PARAM_ERR;

	chn->jpeg = rc;
	chn->cfg.rc_attr = *attr;

	return RETURN_OK;
}

static int venc_map(struct venc_chn *chn, size_t size, uint32_t addr)
{
	void *map = map_shared(chn->fd, size, PROT_READ, addr);

	if (map == MAP_FAILED) {
		venc_close(chn);
		return -ENOMEM;
	}
	chn->map = map;
	chn->map_size = size;

	return 0;
}

static unsigned int venc_flags(const struct venc_chn *chn)
{
	if (is_h265(chn->cfg.chn_attr.enc_type))
		return FH_VEU_H265;
	if (chn->cavlc || h264_attr(chn)->profile == H264_PROFILE_BASELINE)
		return 0;
	if (h264_attr(chn)->profile == H264_PROFILE_HIGH)
		return FH_VEU_CABAC | FH_VEU_8X8;

	return FH_VEU_CABAC;
}

/* The engine for the size the pictures come in */
static int venc_open(struct venc_chn *chn, const struct picture *pic)
{
	struct fh_veu_config cfg = {
		.width = pic->width,
		.height = pic->height,
		.flags = venc_flags(chn),
		/* 3 bits a pixel, which no I picture should come near */
		.stream_size = pic->width * pic->height * 3 / 8 + 65536,
	}, smart;

	if (chn->fd >= 0 && chn->seq.width == pic->width &&
	    chn->seq.height == pic->height && chn->flags == cfg.flags &&
	    chn->type == chn->cfg.chn_attr.enc_type)
		return 0;

	venc_close(chn);
	chn->fd = media_open();
	if (chn->fd < 0)
		return -errno;
	/* Another picture to keep; without room for it a plain sequence */
	smart = cfg;
	smart.flags |= FH_VEU_SMART;
	chn->smart = is_smart(chn->cfg.chn_attr.enc_type) &&
		     !media_ioctl(chn->fd, FH_VEU_CONFIG, &smart);
	if (chn->smart) {
		cfg = smart;
	} else if (media_ioctl(chn->fd, FH_VEU_CONFIG, &cfg)) {
		venc_close(chn);
		return -ENOMEM;
	}
	if (venc_map(chn, cfg.stream_size, cfg.stream_addr))
		return -ENOMEM;

	chn->flags = cfg.flags & ~FH_VEU_SMART;
	chn->type = chn->cfg.chn_attr.enc_type;
	chn->seq.width = pic->width;
	chn->seq.height = pic->height;
	chn->seq.coded_width = cfg.width;
	chn->seq.coded_height = cfg.height;
	chn->want_idr = true;

	return 0;
}

static int jpeg_open(struct venc_chn *chn, const struct picture *pic)
{
	/* 8 bits a pixel; what does not fit is coded again, coarser */
	struct fh_jpeg_config cfg = {
		.stream_size = pic->width * pic->height + 65536,
	};

	if (chn->fd >= 0 && chn->map_size >= cfg.stream_size)
		return 0;

	venc_close(chn);
	chn->fd = media_open();
	if (chn->fd < 0)
		return -errno;
	if (media_ioctl(chn->fd, FH_JPEG_CONFIG, &cfg)) {
		venc_close(chn);
		return -ENOMEM;
	}

	return venc_map(chn, cfg.stream_size, cfg.stream_addr);
}

static void venc_push(struct venc_chn *chn, struct packet *pkt)
{
	pthread_mutex_lock(&venc.lock);
	pkt->serial = venc.serial++;
	*chn->tail = pkt;
	chn->tail = &pkt->next;
	chn->packets++;
	chn->queued += pkt->size;
	pthread_cond_broadcast(&venc.cond);
	pthread_mutex_unlock(&venc.lock);
}

static void add_nalu(FH_H26X_STREAM *s, FH_ENC_NALU_TYPE type, uint8_t *start,
		     size_t len)
{
	s->nalu[s->nalu_cnt].type = type;
	s->nalu[s->nalu_cnt].start = start;
	s->nalu[s->nalu_cnt].length = len;
	s->nalu_cnt++;
	s->length += len;
}

/* The picture with its headers, to the queue */
static void venc_queue(struct venc_chn *chn, const struct fh_veu_frame *frame,
		       const struct sets *sets, uint64_t time_us)
{
	size_t size = frame->header_len + frame->bytes;
	struct packet *pkt = malloc(sizeof(*pkt) + size);
	bool h265 = chn->flags & FH_VEU_H265;
	bool idr = frame->idr == FH_VEU_IDR;
	FH_H26X_STREAM *s;
	unsigned int i;
	uint8_t *p;
	int type;

	if (!pkt) {
		chn->want_idr = true;
		return;
	}

	memset(pkt, 0, sizeof(*pkt));
	pkt->stream.stmtype = h265 ? FH_STREAM_H265 : FH_STREAM_H264;
	pkt->stream.chan = chn - venc.chn;
	pkt->stream.info.MeanQp = frame->qp;
	s = &pkt->stream.h264_stream;
	s->start = pkt->data;
	s->frame_type = idr ? FH_FRAME_I : FH_FRAME_P;
	s->ref_type = idr ? FH_REF_IDR : FH_REF_P_REF_IDR;
	s->time_stamp = time_us;
	p = pkt->data;
	memcpy(p, frame->header, frame->header_len);
	for (i = 0; frame->header_len && i < sets->num; i++) {
		add_nalu(s, sets->nal[i].type, p, sets->nal[i].len);
		p += sets->nal[i].len;
	}
	memcpy(p, chn->map + frame->offset, frame->bytes);
	if (h265)
		type = idr ? NALU_H265_IDR_W_RADL : NALU_H265_TRAIL_R;
	else
		type = idr ? NALU_IDR : NALU_P_SLICE;
	add_nalu(s, type, p, frame->bytes);
	pkt->size = s->length;
	venc_push(chn, pkt);
}

static int venc_jpeg(struct venc_chn *chn, const struct picture *pic)
{
	bool single = chn->cfg.chn_attr.enc_type == FH_JPEG;
	struct fh_jpeg_frame frame = {
		.luma = pic->luma, .chroma = pic->chroma,
		.stride = pic->stride, .width = pic->width,
		.height = pic->height,
		.rotate = single ? chn->cfg.chn_attr.jpeg_attr.rotate :
				   chn->cfg.chn_attr.mjpeg_attr.rotate,
	};
	FH_JPEG_STREAM *s;
	struct packet *pkt;
	int ret, qp;

	/* The lines that pad the picture would come first */
	if (frame.rotate > 3 ||
	    ((frame.rotate == 1 || frame.rotate == 2) && frame.height % 16))
		return NOT_SUPPORT;
	if (jpeg_open(chn, pic))
		return MEM_NULL;

	qp = jpeg_rc_qp(&chn->jpeg);
	for (;;) {
		jpeg_quant(qp, frame.quant);
		ret = media_ioctl(chn->fd, FH_JPEG_PICTURE, &frame);
		if (ret != -ENOSPC || qp > 4 * JPEG_MAX_QP)
			break;
		qp = 2 * qp + 1;
	}
	if (ret)
		return SDK_ERR;
	jpeg_rc_update(&chn->jpeg, qp, frame.bytes * 8);

	pkt = malloc(sizeof(*pkt) + frame.bytes);
	if (!pkt)
		return MEM_NULL;
	memset(pkt, 0, sizeof(*pkt));
	memcpy(pkt->data, chn->map, frame.bytes);
	if (frame.rotate & 1)
		jpeg_set_size(pkt->data, frame.bytes, pic->height, pic->width);
	else
		jpeg_set_size(pkt->data, frame.bytes, pic->width, pic->height);
	pkt->size = frame.bytes;
	pkt->stream.stmtype = single ? FH_STREAM_JPEG : FH_STREAM_MJPEG;
	s = &pkt->stream.jpeg_stream;
	pkt->stream.chan = chn - venc.chn;
	s->start = pkt->data;
	s->length = frame.bytes;
	s->time_stamp = pic->time_us;
	s->qp = qp;
	venc_push(chn, pkt);

	return RETURN_OK;
}

/*
 * An IDR picture every interval; in a smart sequence, while the background
 * model runs, when it has a new background, and key pictures in between
 */
static unsigned int venc_picture_type(struct venc_chn *chn)
{
	unsigned int interval = h264_attr(chn)->i_frame_intterval;
	struct fh_bgm_state bgm;
	bool known;

	known = chn->smart && interval > 1 && chn->gop_pos < MAX_GOP &&
		!media_ioctl(chn->fd, FH_BGM_STATE, &bgm);
	if (!chn->want_idr && known && !chn->background)
		chn->background = bgm.background;
	if (chn->want_idr || !interval ||
	    (known ? chn->background != bgm.background :
		     chn->gop_pos >= interval)) {
		chn->background = known ? bgm.background : 0;
		rc_smart(&chn->rc, known);
		return FH_VEU_IDR;
	}

	rc_smart(&chn->rc, known);

	return known && chn->gop_pos % interval == 0 ? FH_VEU_KEY : 0;
}

static enum rc_type venc_rc_type(const struct fh_veu_frame *frame)
{
	return frame->idr == FH_VEU_IDR ? RC_IDR :
	       frame->idr == FH_VEU_KEY ? RC_KEY : RC_P;
}

int venc_encode(unsigned int index, const struct picture *pic)
{
	struct venc_chn *chn = &venc.chn[index];
	struct fh_veu_frame frame = { 0 };
	struct sets sets = { 0 };
	bool full;
	int ret, qp;

	pthread_mutex_lock(&chn->lock);
	ret = NOT_READY;
	if (!chn->started)
		goto unlock;

	/* A gap is made whole by the next IDR picture */
	pthread_mutex_lock(&venc.lock);
	full = chn->packets >= MAX_PACKETS || chn->queued >= MAX_QUEUED;
	pthread_mutex_unlock(&venc.lock);
	if (full)
		goto unlock;

	if (is_jpeg(chn->cfg.chn_attr.enc_type)) {
		ret = venc_jpeg(chn, pic);
		goto unlock;
	}

	ret = MEM_NULL;
	if (venc_open(chn, pic))
		goto unlock;

	frame.luma = pic->luma;
	frame.chroma = pic->chroma;
	frame.stride = pic->stride;
	frame.idr = venc_picture_type(chn);

	qp = rc_qp(&chn->rc, venc_rc_type(&frame));
	for (;;) {
		frame.qp = qp;
		if (frame.idr == FH_VEU_IDR && !frame.header_len) {
			sets_make(&sets, &chn->seq, chn->flags |
				  (chn->smart ? FH_VEU_SMART : 0),
				  frame.header, sizeof(frame.header));
			frame.header_len = sets.len;
			chn->gop_pos = 0;
		}
		ret = media_ioctl(chn->fd, FH_VEU_PICTURE, &frame);
		/* Larger than the buffer, and the reference gone with it */
		if (ret != -ENOSPC || qp == 51)
			break;
		qp = qp + 8 > 51 ? 51 : qp + 8;
		frame.idr = FH_VEU_IDR;
	}
	if (ret) {
		chn->want_idr = true;
		ret = SDK_ERR;
		goto unlock;
	}

	chn->want_idr = false;
	chn->gop_pos++;
	rc_update(&chn->rc, venc_rc_type(&frame), qp, frame.bytes * 8);
	venc_queue(chn, &frame, &sets, pic->time_us);

unlock:
	pthread_mutex_unlock(&chn->lock);

	return ret;
}

static void venc_stop(struct venc_chn *chn)
{
	pthread_mutex_lock(&chn->lock);
	chn->started = false;
	chn->rc.running = false;
	venc_close(chn);
	pthread_mutex_unlock(&chn->lock);
	venc_flush(chn);
}

void venc_exit(void)
{
	int i;

	for (i = 0; i < NUM_VENC; i++) {
		struct venc_chn *chn = &venc.chn[i];

		if (!chn->created)
			continue;
		venc_stop(chn);
		pthread_mutex_lock(&venc.lock);
		free(chn->taken);
		chn->taken = NULL;
		pthread_mutex_unlock(&venc.lock);
		chn->created = false;
		chn->configured = false;
	}
}

EXPORT FH_SINT32 FH_VENC_CreateChn(FH_UINT32 chan, const FH_VENC_CHN_CAP *cap)
{
	struct venc_chn *chn;

	if (chan >= NUM_VENC)
		return CHAN_ERR;
	if (!cap)
		return PARAM_NULL;

	chn = &venc.chn[chan];
	if (chn->created)
		return HAS_CREATED;
	chn->cap = *cap;
	chn->head = NULL;
	chn->tail = &chn->head;
	chn->created = true;

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VENC_SetChnAttr(FH_UINT32 chan,
				    const FH_VENC_CHN_CONFIG *cfg)
{
	struct venc_chn *chn;
	int ret;

	if (chan >= NUM_VENC)
		return CHAN_ERR;
	if (!cfg)
		return PARAM_NULL;

	chn = &venc.chn[chan];
	if (!chn->created)
		return NOT_INIT;
	if (!(is_h264(cfg->chn_attr.enc_type) ||
	      is_h265(cfg->chn_attr.enc_type) ||
	      is_jpeg(cfg->chn_attr.enc_type)) ||
	    !(chn->cap.support_type & cfg->chn_attr.enc_type))
		return NOT_SUPPORT;

	pthread_mutex_lock(&chn->lock);
	if (is_jpeg(chn->cfg.chn_attr.enc_type) !=
	    is_jpeg(cfg->chn_attr.enc_type))
		venc_close(chn);
	chn->cfg.chn_attr = cfg->chn_attr;
	if (is_jpeg(cfg->chn_attr.enc_type))
		ret = venc_set_jpeg(chn, &cfg->rc_attr);
	else
		ret = venc_set_rc(chn, &cfg->rc_attr);
	/* Single pictures are submitted without a start */
	if (!ret && cfg->chn_attr.enc_type == FH_JPEG)
		chn->started = true;
	chn->configured = !ret;
	pthread_mutex_unlock(&chn->lock);

	return ret;
}

EXPORT FH_SINT32 FH_VENC_GetChnAttr(FH_UINT32 chan, FH_VENC_CHN_CONFIG *cfg)
{
	if (chan >= NUM_VENC)
		return CHAN_ERR;
	if (!cfg)
		return PARAM_NULL;
	if (!venc.chn[chan].configured)
		return NOT_INIT;
	*cfg = venc.chn[chan].cfg;

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VENC_SetRCAttr(FH_UINT32 chan, const FH_VENC_RC_ATTR *attr)
{
	struct venc_chn *chn;
	int ret;

	if (chan >= NUM_VENC)
		return CHAN_ERR;
	if (!attr)
		return PARAM_NULL;

	chn = &venc.chn[chan];
	if (!chn->configured)
		return NOT_INIT;

	pthread_mutex_lock(&chn->lock);
	if (is_jpeg(chn->cfg.chn_attr.enc_type))
		ret = venc_set_jpeg(chn, attr);
	else
		ret = venc_set_rc(chn, attr);
	pthread_mutex_unlock(&chn->lock);

	return ret;
}

EXPORT FH_SINT32 FH_VENC_GetRCAttr(FH_UINT32 chan, FH_VENC_RC_ATTR *attr)
{
	if (chan >= NUM_VENC)
		return CHAN_ERR;
	if (!attr)
		return PARAM_NULL;
	if (!venc.chn[chan].configured)
		return NOT_INIT;
	*attr = venc.chn[chan].cfg.rc_attr;

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VENC_SetH264Entropy(FH_UINT32 chan,
					const FH_H264_ENTROPY *entropy)
{
	if (chan >= NUM_VENC)
		return CHAN_ERR;
	if (!entropy)
		return PARAM_NULL;

	if (entropy->entropy_coding_mode > 1 || entropy->cabac_init_idc)
		return NOT_SUPPORT;

	/* The next picture opens the engine again if it has to */
	pthread_mutex_lock(&venc.chn[chan].lock);
	venc.chn[chan].cavlc = !entropy->entropy_coding_mode;
	pthread_mutex_unlock(&venc.chn[chan].lock);

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VENC_StartRecvPic(FH_UINT32 chan)
{
	struct venc_chn *chn;

	if (chan >= NUM_VENC)
		return CHAN_ERR;

	chn = &venc.chn[chan];
	if (!chn->configured)
		return NOT_INIT;

	pthread_mutex_lock(&chn->lock);
	chn->started = true;
	chn->want_idr = true;
	pthread_mutex_unlock(&chn->lock);

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VENC_StopRecvPic(FH_UINT32 chan)
{
	if (chan >= NUM_VENC)
		return CHAN_ERR;
	if (venc.chn[chan].created)
		venc_stop(&venc.chn[chan]);

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VENC_RequestIDR(FH_UINT32 chan)
{
	if (chan >= NUM_VENC)
		return CHAN_ERR;

	pthread_mutex_lock(&venc.chn[chan].lock);
	venc.chn[chan].want_idr = true;
	pthread_mutex_unlock(&venc.chn[chan].lock);

	return RETURN_OK;
}

EXPORT FH_SINT32 FH_VENC_Submit_ENC_Ex(FH_UINT32 chan, const FH_ENC_FRAME *frame,
				       FH_VPU_VO_MODE mode)
{
	struct picture pic;

	if (chan >= NUM_VENC)
		return CHAN_ERR;
	if (!frame)
		return PARAM_NULL;
	(void)mode;

	pic.luma = (uintptr_t)frame->lumma_addr;
	pic.chroma = (uintptr_t)frame->chroma_addr;
	pic.width = frame->size.u32Width;
	pic.height = frame->size.u32Height;
	pic.stride = vpss_stride(pic.luma);
	if (!pic.stride)
		pic.stride = (pic.width + 31) / 32 * 32;
	pic.time_us = frame->time_stamp;

	return venc_encode(chan, &pic);
}

/* The oldest picture of a channel whose last one has been released */
static struct packet *venc_take(FH_UINT32 types)
{
	struct venc_chn *best = NULL;
	struct packet *pkt;
	int i;

	for (i = 0; i < NUM_VENC; i++) {
		struct venc_chn *chn = &venc.chn[i];

		if (!chn->created || !chn->head || chn->taken ||
		    !(chn->head->stream.stmtype & types))
			continue;
		if (!best || (int)(chn->head->serial - best->head->serial) < 0)
			best = chn;
	}
	if (!best)
		return NULL;

	pkt = best->head;
	best->head = pkt->next;
	if (!best->head)
		best->tail = &best->head;
	best->packets--;
	best->queued -= pkt->size;
	best->taken = pkt;

	return pkt;
}

static int venc_get(FH_UINT32 types, FH_VENC_STREAM *stream, unsigned int ms)
{
	struct timespec until;
	struct packet *pkt;
	int ret = 0;

	if (!stream)
		return PARAM_NULL;

	clock_gettime(CLOCK_REALTIME, &until);
	until.tv_sec += ms / 1000;
	pthread_mutex_lock(&venc.lock);
	while (!(pkt = venc_take(types)) && ms && !ret)
		ret = pthread_cond_timedwait(&venc.cond, &venc.lock, &until);
	if (pkt)
		*stream = pkt->stream;
	pthread_mutex_unlock(&venc.lock);

	return pkt ? RETURN_OK : GET_STREAM_EMPTY;
}

EXPORT FH_SINT32 FH_VENC_GetStream(FH_UINT32 types, FH_VENC_STREAM *stream)
{
	return venc_get(types, stream, 0);
}

EXPORT FH_SINT32 FH_VENC_GetStream_Block(FH_UINT32 types,
					 FH_VENC_STREAM *stream)
{
	return venc_get(types, stream, 2000);
}

EXPORT FH_SINT32 FH_VENC_ReleaseStream(FH_UINT32 chan)
{
	if (chan >= NUM_VENC)
		return CHAN_ERR;

	pthread_mutex_lock(&venc.lock);
	free(venc.chn[chan].taken);
	venc.chn[chan].taken = NULL;
	/* Its next one may be what somebody waits for */
	pthread_cond_broadcast(&venc.cond);
	pthread_mutex_unlock(&venc.lock);

	return RETURN_OK;
}
