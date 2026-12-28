// SPDX-License-Identifier: GPL-2.0
/*
 * The JPEG encoder's channels.
 *
 * A channel gets pictures from the module that it is bound to or from user
 * space, up to 8 at a time. One thread encodes the pictures of all channels
 * into each channel's ring buffer, where user space reads the files.
 */
#include <linux/kthread.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>

#include "jpeg_common.h"
#include "jpeg_api.h"
#include "jpeg_mpp.h"

#define JPEGE_ERR(code)		FY_ERR(FY_ID_JPEGE, code)
#define ERR_INVALID_CHN		JPEGE_ERR(2)
#define ERR_ILLEGAL_PARAM	JPEGE_ERR(FY_ERR_ILLEGAL_PARAM)
#define ERR_EXIST		JPEGE_ERR(4)
#define ERR_UNEXIST		JPEGE_ERR(FY_ERR_UNEXIST)
#define ERR_NOT_CONFIG		JPEGE_ERR(7)
#define ERR_NOT_SUPPORT		JPEGE_ERR(8)
#define ERR_NOT_PERM		JPEGE_ERR(FY_ERR_NOT_PERM)
#define ERR_NOMEM		JPEGE_ERR(FY_ERR_NOMEM)
#define ERR_BUF_EMPTY		JPEGE_ERR(14)
#define ERR_BUF_FULL		JPEGE_ERR(15)
#define ERR_NOTREADY		JPEGE_ERR(FY_ERR_NOTREADY)

/* The user of the pools' blocks */
#define VB_UID_JPEGE		7

#define JPEGE_MAX_W		4096
#define JPEGE_MAX_H		3072
#define JPEGE_PICS		8
#define JPEGE_STREAMS		128
#define JPEGE_DEF_MAX_STREAMS	200
#define JPEGE_DEF_QFACTOR	70
#define JPEGE_TIMEOUT		200	/* ms */
#define JPEGE_ALIGN		256	/* of a file in the buffer */

/* A file has its channel in private_data after JPEGE_IOC_SET_CHN */
#define JPEGE_FILE_MAGIC	0xa5a50000
#define JPEGE_FILE_NO_CHN	0xffff

struct jpege_attr {
	u32 max_w;
	u32 max_h;
	u32 buf_size;
	u32 w;
	u32 h;
};

struct jpege_status {
	u32 pics;
	u32 left_bytes;
	u32 streams;
	u32 packs;		/* of the current stream */
	u32 recv_left;
	u32 enc_left;
};

struct jpege_param {
	u32 qfactor;
	u8 luma[64];
	u8 cb[64];		/* of both chroma planes */
	u8 cr[64];
	u32 mcu_per_ecs;
};

struct jpege_crop {
	u32 enable;
	s32 x;
	s32 y;
	u32 w;
	u32 h;
};

struct jpege_buf_info {
	u32 phys;
	u32 virt;
	u32 size;
	u32 reserved;
};

/* The SDK's VENC_PACK_S, then the time to wait */
struct jpege_stream_info {
	u32 phys;
	u32 virt;
	u32 len;
	u32 reserved;
	u64 pts;
	u32 frame_end;
	s32 timeout;		/* ms; -1 for ever */
};
static_assert(sizeof(struct jpege_stream_info) == 0x20);

#define JPEGE_IOC_CREATE	_IOW('J', 0x00, struct jpege_attr)
#define JPEGE_IOC_DESTROY	_IOW('J', 0x01, u32)
#define JPEGE_IOC_RESET		_IO('J', 0x02)
#define JPEGE_IOC_START		_IOW('J', 0x03, u32)
#define JPEGE_IOC_START_EX	_IOW('J', 0x04, u32)
#define JPEGE_IOC_STOP		_IOW('J', 0x05, u32)
#define JPEGE_IOC_QUERY		_IOR('J', 0x06, struct jpege_status)
#define JPEGE_IOC_SET_ATTR	_IOW('J', 0x07, struct jpege_attr)
#define JPEGE_IOC_GET_ATTR	_IOWR('J', 0x08, struct jpege_attr)
#define JPEGE_IOC_GET_STREAM	_IOWR('J', 0x09, struct jpege_stream_info)
#define JPEGE_IOC_RELEASE	_IOW('J', 0x0a, struct jpege_stream_info)
#define JPEGE_IOC_SEND		_IOW('J', 0x0b, struct video_frame_info)
#define JPEGE_IOC_SET_PRIO	_IOWR('J', 0x0c, u32)
#define JPEGE_IOC_GET_PRIO	_IOWR('J', 0x0d, u32)
#define JPEGE_IOC_SET_MAX	_IOWR('J', 0x0e, u32)
#define JPEGE_IOC_GET_MAX	_IOWR('J', 0x0f, u32)
#define JPEGE_IOC_GET_BUF	_IOWR('J', 0x10, struct jpege_buf_info)
#define JPEGE_IOC_SET_PARAM	_IOWR('J', 0x11, struct jpege_param)
#define JPEGE_IOC_GET_PARAM	_IOWR('J', 0x12, struct jpege_param)
#define JPEGE_IOC_SET_CHN	_IOW('J', 0x14, u32)
#define JPEGE_IOC_CLEAR_CHN	_IO('J', 0x15)	/* takes a u32 all the same */
#define JPEGE_IOC_SET_CROP	_IOWR('J', 0x1a, struct jpege_crop)
#define JPEGE_IOC_GET_CROP	_IOWR('J', 0x1b, struct jpege_crop)
#define JPEGE_IOC_SET_THRESH	_IOWR('J', 0x1c, u32)
#define JPEGE_IOC_GET_THRESH	_IOWR('J', 0x1d, u32)

struct jpege_stream {
	u32 phys;
	u32 len;
	u64 pts;
	bool released;		/* but an older one is not */
};

struct jpege_stats {
	/* pictures */
	u32 sent;
	u32 queued;
	u32 bad;
	u32 bad_size;
	u32 stopped;
	u32 pics_full;
	u32 padded;
	/* files */
	u32 coded;
	u32 failed;
	u32 got;
	u32 released;
	u32 asked;
	u32 buf_full;
	u32 streams_full;
	u32 again;
};

struct jpege_queues {
	struct video_frame_info pics[JPEGE_PICS];
	struct jpege_stream streams[JPEGE_STREAMS];
};

struct jpege_chn {
	/* Held while a picture is encoded; the spin lock is inside it */
	struct mutex mutex;
	wait_queue_head_t wait;
	bool created;

	struct jpege_attr attr;
	struct jpege_param param;
	struct jpege_crop crop;
	u32 max_streams;
	struct jpege_stats stats;

	/* The pictures, a ring: the senders add with only the spin lock */
	spinlock_t lock;
	bool receiving;
	bool counted;		/* started for so many pictures */
	u32 recv_left;
	u32 enc_left;
	u32 pic_head;
	u32 pic_cnt;

	/* The files, a ring: the first stream_got ones are with user space */
	u32 stream_head;
	u32 stream_cnt;
	u32 stream_got;
	u32 left_bytes;
	u32 buf_phys;
	u32 buf_rd;
	u32 buf_wr;

	struct jpege_queues *q;
};

static struct jpege_chn chns[JPEGE_MAX_CHN];
static u32 max_chn;
static bool jpege_up;
static u32 buf_threshold;	/* start with this % of the picture's w * h free */
static struct task_struct *enc_task;
static DECLARE_WAIT_QUEUE_HEAD(enc_wait);
static struct jpege_stats last_stats;
static u32 last_chn;

/* ---- the ring buffer ---- */

static u32 streams_ready(const struct jpege_chn *c)
{
	return READ_ONCE(c->stream_cnt) - READ_ONCE(c->stream_got);
}

/* Where the next file goes, if there is room enough for it to start */
static bool buf_space(const struct jpege_chn *c, u32 *start, u32 *room)
{
	u32 base = c->buf_phys, size = c->attr.buf_size, end = base + size;
	u32 need = max(READ_ONCE(buf_threshold) * c->attr.w * c->attr.h / 100, 1);

	*start = c->buf_wr;
	*room = end - c->buf_wr;
	if (!c->stream_cnt) {
		if (*room < need) {
			*start = base;
			*room = size;
		}
	} else if (size - c->left_bytes < need) {
		return false;
	} else if (c->buf_wr <= c->buf_rd) {
		*room = c->buf_rd - c->buf_wr;
	} else if (*room < need) {
		*start = base;
		*room = c->buf_rd - base;
	}
	return *room >= need;
}

/* For a file of len bytes that did not fit where buf_space() said */
static bool buf_space_again(const struct jpege_chn *c, u32 len, u32 *start, u32 *room)
{
	u32 base = c->buf_phys;

	if (*start == base)
		return false;
	if (!c->stream_cnt)
		*room = c->attr.buf_size;
	else if (c->buf_wr > c->buf_rd)
		*room = c->buf_rd - base;
	else
		return false;
	*start = base;
	return *room >= len;
}

static u32 buf_after(const struct jpege_chn *c, const struct jpege_stream *s)
{
	return min(ALIGN(s->phys + s->len, JPEGE_ALIGN), c->buf_phys + c->attr.buf_size);
}

static void streams_reset(struct jpege_chn *c)
{
	c->stream_head = 0;
	c->stream_cnt = 0;
	c->stream_got = 0;
	c->left_bytes = 0;
	c->buf_rd = c->buf_phys;
	c->buf_wr = c->buf_phys;
}

static struct jpege_stream *stream_at(struct jpege_chn *c, u32 n)
{
	return &c->q->streams[(c->stream_head + n) % JPEGE_STREAMS];
}

static void stream_add(struct jpege_chn *c, u32 phys, u32 len, u64 pts)
{
	struct jpege_stream *s = stream_at(c, c->stream_cnt);

	*s = (struct jpege_stream) { .phys = phys, .len = len, .pts = pts };
	if (!c->stream_cnt)
		c->buf_rd = phys;
	c->buf_wr = buf_after(c, s);
	c->left_bytes += len;
	WRITE_ONCE(c->stream_cnt, c->stream_cnt + 1);
}

/* The space comes back in the files' order, whatever order they come back in */
static bool stream_release(struct jpege_chn *c, u32 phys)
{
	struct jpege_stream *s;
	u32 i;

	for (i = 0; i < c->stream_got; i++) {
		s = stream_at(c, i);
		if (s->phys == phys && !s->released)
			break;
	}
	if (i == c->stream_got)
		return false;
	s->released = true;

	while (c->stream_got && (s = stream_at(c, 0))->released) {
		c->buf_rd = buf_after(c, s);
		c->left_bytes -= s->len;
		c->stream_head = (c->stream_head + 1) % JPEGE_STREAMS;
		c->stream_got--;
		c->stream_cnt--;
	}
	return true;
}

/* ---- pictures in ---- */

/* Stop and let the waiting pictures go. Call with the mutex held. */
static void pics_drop(struct jpege_chn *c)
{
	struct { u32 pool, phys; } drop[JPEGE_PICS];
	struct video_frame_info *f;
	u32 i, n;

	spin_lock_bh(&c->lock);
	c->receiving = false;
	c->counted = false;
	c->recv_left = 0;
	c->enc_left = 0;
	n = c->pic_cnt;
	for (i = 0; i < n; i++) {
		f = &c->q->pics[(c->pic_head + i) % JPEGE_PICS];
		drop[i].pool = f->pool;
		drop[i].phys = f->phys[0];
	}
	c->pic_cnt = 0;
	spin_unlock_bh(&c->lock);

	for (i = 0; i < n; i++)
		VB_UserSub(drop[i].pool, drop[i].phys, VB_UID_JPEGE);
}

static int pic_check(struct jpege_chn *c, const struct video_frame_info *f)
{
	if (f->compress_mode != COMPRESS_MODE_NONE &&
	    f->compress_mode != COMPRESS_MODE_TILE_192 &&
	    f->compress_mode != COMPRESS_MODE_TILE_224 &&
	    f->compress_mode != COMPRESS_MODE_TILE_256) {
		jpeg_err("compress mode %u is not supported\n", f->compress_mode);
		return ERR_ILLEGAL_PARAM;
	}
	if (f->pixel_format != PIXEL_FORMAT_YUV_SEMIPLANAR_420 &&
	    f->pixel_format != PIXEL_FORMAT_YUV_420_BLOCK) {
		jpeg_err("pixel format %u is not supported\n", f->pixel_format);
		return ERR_ILLEGAL_PARAM;
	}
	if (f->video_format >= VIDEO_FORMAT_BUTT) {
		jpeg_err("video format %u is not supported\n", f->video_format);
		return ERR_ILLEGAL_PARAM;
	}
	if (f->width != c->attr.w || f->height != c->attr.h) {
		jpeg_err("the picture is %ux%u, the channel %ux%u\n",
			 f->width, f->height, c->attr.w, c->attr.h);
		c->stats.bad_size++;
		return ERR_ILLEGAL_PARAM;
	}
	if (c->crop.enable) {
		if (f->compress_mode != COMPRESS_MODE_NONE) {
			jpeg_err("cannot crop a compressed picture\n");
			return ERR_ILLEGAL_PARAM;
		}
		/* The channel's size may be a new one */
		if ((u64)c->crop.x + c->crop.w > f->width ||
		    (u64)c->crop.y + c->crop.h > f->height) {
			jpeg_err("the crop is outside the picture\n");
			return ERR_ILLEGAL_PARAM;
		}
	}
	if (!VB_IsBlkValid(f->pool, f->phys[0])) {
		jpeg_err("no block at 0x%08x in pool %u\n", f->phys[0], f->pool);
		return ERR_ILLEGAL_PARAM;
	}
	return 0;
}

/*
 * User space says where the planes are and how long their lines, and the codec
 * reads what it is told to. What a compressed picture takes is not known.
 */
static int pic_check_room(const struct video_frame_info *f)
{
	u64 luma = (u64)f->stride[0] * f->height;

	if (f->compress_mode != COMPRESS_MODE_NONE)
		return 0;
	if (luma > jpeg_media_room(f->phys[0]) || luma / 2 > jpeg_media_room(f->phys[1])) {
		jpeg_err("no media memory for %ux%u, stride %u, at 0x%08x and 0x%08x\n",
			 f->width, f->height, f->stride[0], f->phys[0], f->phys[1]);
		return ERR_ILLEGAL_PARAM;
	}
	return 0;
}

static void pad_right(void *plane, u32 w, u32 h, u32 stride, u32 pad)
{
	for (; h; h--, plane += stride)
		memcpy(plane + w, plane + w - pad, pad);
}

/*
 * The codec takes whole blocks of 16x16. Where the stride leaves the space,
 * repeat what is at the right edge. Molchip's never does so at the bottom.
 */
static int pic_pad(struct jpege_chn *c, const struct video_frame_info *f)
{
	u32 w = f->width, h = f->height, stride = f->stride[0];
	u32 pad = ALIGN(w, 16) - w;
	u32 blk = VB_Phy2Handle(f->phys[0]);
	void *virt = blk == VB_INVALID ? NULL : VB_Handle2Kern(blk);
	u32 y, uv, size;

	if (!virt) {
		jpeg_err("no address for the block at 0x%08x\n", f->phys[0]);
		return FY_FAILURE;
	}
	if ((pad && stride != w + pad) ||
	    (h % 16 && f->phys[1] - f->phys[0] != stride * ALIGN(h, 16))) {
		jpeg_err("%ux%u with stride %u is not in blocks of 16x16\n", w, h, stride);
		c->stats.bad_size++;
		return FY_FAILURE;
	}

	/* The picture may start inside its block */
	y = f->phys[0] - VB_Handle2Phys(blk);
	uv = f->phys[1] - VB_Handle2Phys(blk);
	size = VB_Handle2BlkSize(blk);
	if (pad && pad <= w && (u64)y + stride * h <= size &&
	    (u64)uv + stride * (h / 2) <= size) {
		pad_right(virt + y, w, h, stride, pad);
		pad_right(virt + uv, w, h / 2, stride, pad);
	}
	c->stats.padded++;
	return 0;
}

static int pic_queue(struct jpege_chn *c, const struct video_frame_info *f, bool bound)
{
	int ret;

	spin_lock_bh(&c->lock);
	if (!c->receiving) {
		ret = ERR_NOTREADY;
	} else if (c->pic_cnt == JPEGE_PICS) {
		ret = ERR_BUF_FULL;
	} else {
		ret = VB_UserAdd(f->pool, f->phys[0], VB_UID_JPEGE);
	}
	if (!ret) {
		c->q->pics[(c->pic_head + c->pic_cnt) % JPEGE_PICS] = *f;
		c->pic_cnt++;
		c->stats.queued++;
		/* As Molchip's: pictures from user space do not count here */
		if (bound && c->counted && !--c->recv_left)
			c->receiving = false;
	}
	spin_unlock_bh(&c->lock);

	if (!ret)
		wake_up(&enc_wait);
	return ret;
}

/* From the channel that this one is bound to; may be in a tasklet */
static int jpege_receive(u32 dev, u32 chn, u32 block, u32 type, void *data)
{
	struct video_frame_info *f = data;
	struct jpege_chn *c;
	int ret;

	if (chn >= max_chn)
		return ERR_INVALID_CHN;
	c = &chns[chn];
	if (!READ_ONCE(c->created))
		return ERR_UNEXIST;
	c->stats.sent++;
	if (!READ_ONCE(c->receiving)) {
		c->stats.stopped++;
		return ERR_NOTREADY;
	}
	if (type != MPP_DATA_VDEC_FRAME && type != MPP_DATA_VPSS_FRAME) {
		jpeg_err("channel %u: data of type %u\n", chn, type);
		return ERR_ILLEGAL_PARAM;
	}
	ret = pic_check(c, f);
	if (ret) {
		c->stats.bad++;
		return ret;
	}
	if ((f->width % 16 || f->height % 16) && READ_ONCE(c->pic_cnt) < JPEGE_PICS &&
	    f->pixel_format == PIXEL_FORMAT_YUV_SEMIPLANAR_420 &&
	    f->compress_mode == COMPRESS_MODE_NONE) {
		ret = pic_pad(c, f);
		if (ret)
			return ret;
	}
	ret = pic_queue(c, f, true);
	if (ret == ERR_BUF_FULL)
		c->stats.pics_full++;
	return ret;
}

/* ---- the encoder ---- */

static bool jpege_encode(struct jpege_chn *c, const struct video_frame_info *f,
			 u32 start, u32 room)
{
	struct EncParam ep = {
		.Luma_Addr = f->phys[0],
		.Chroma_Addr = f->phys[1],
		.Img_Size = { .W = f->width, .H = f->height },
		.Img_Roi = { .W = f->width, .H = f->height },
		.Stride = f->stride[0],
		.Format = JPEG_FMT_YUV,
		.EncEn = 1,
		.DcmpEn = f->compress_mode != COMPRESS_MODE_NONE,
		.Qfactor = 128,		/* the tables below */
		.timeout = JPEGE_TIMEOUT,
	};
	bool again = false;
	u32 len;

	if (c->crop.enable) {
		ep.Img_Roi.X = c->crop.x;
		ep.Img_Roi.Y = c->crop.y;
		ep.Img_Roi.W = c->crop.w;
		ep.Img_Roi.H = c->crop.h;
	}
	if (f->compress_mode == COMPRESS_MODE_TILE_224)
		ep.ByteMode = 1;
	else if (f->compress_mode == COMPRESS_MODE_TILE_256)
		ep.ByteMode = 2;
	if (!ep.DcmpEn && f->pixel_format == PIXEL_FORMAT_YUV_SEMIPLANAR_420)
		ep.ScanMode = 2;
	if (c->param.mcu_per_ecs) {
		ep.EcsEn = 1;
		ep.NRST = c->param.mcu_per_ecs - 1;
	}
	memcpy(ep.LumaQTbl, c->param.luma, sizeof(ep.LumaQTbl));
	memcpy(ep.ChromaQTbl, c->param.cb, sizeof(ep.ChromaQTbl));

	for (;;) {
		ep.JPG_Addr = start;
		ep.JPG_BufSize = room;
		if (JPEG_Enc(&ep, &len))
			return false;
		if (len <= room)
			break;
		if (again || !buf_space_again(c, len, &start, &room)) {
			jpeg_err("no room for a file of %u bytes\n", len);
			return false;
		}
		c->stats.again++;
		again = true;
	}
	stream_add(c, start, len, f->pts);
	return true;
}

/*
 * After the number of pictures that it was started for, a channel keeps the
 * others until it is started again or stopped.
 */
static bool encoding(const struct jpege_chn *c)
{
	return READ_ONCE(c->receiving) || READ_ONCE(c->counted);
}

/* One picture of the channel, if it has one and room for the file */
static void jpege_work(struct jpege_chn *c)
{
	struct video_frame_info *f;
	u32 start, room, pool, phys;

	if (!READ_ONCE(c->pic_cnt))
		return;

	mutex_lock(&c->mutex);
	/* With the mutex, only this takes pictures out */
	if (!c->created || !READ_ONCE(c->pic_cnt) || !encoding(c))
		goto out;
	if (!buf_space(c, &start, &room)) {
		c->stats.buf_full++;
		goto out;
	}
	if (streams_ready(c) >= c->max_streams || c->stream_cnt == JPEGE_STREAMS) {
		c->stats.streams_full++;
		goto out;
	}

	f = &c->q->pics[c->pic_head];
	pool = f->pool;
	phys = f->phys[0];
	if (jpege_encode(c, f, start, room)) {
		c->stats.coded++;
		wake_up_all(&c->wait);
	} else {
		c->stats.failed++;
	}

	spin_lock_bh(&c->lock);
	c->pic_head = (c->pic_head + 1) % JPEGE_PICS;
	c->pic_cnt--;
	if (c->counted && !--c->enc_left)
		c->counted = false;
	spin_unlock_bh(&c->lock);
	VB_UserSub(pool, phys, VB_UID_JPEGE);
out:
	mutex_unlock(&c->mutex);
}

/* A look without the locks: jpege_work() looks again */
static bool jpege_has_work(void)
{
	u32 i, start, room;

	for (i = 0; i < max_chn; i++) {
		struct jpege_chn *c = &chns[i];

		if (READ_ONCE(c->pic_cnt) && encoding(c) && streams_ready(c) < READ_ONCE(c->max_streams) &&
		    READ_ONCE(c->stream_cnt) < JPEGE_STREAMS && buf_space(c, &start, &room))
			return true;
	}
	return false;
}

static int jpege_thread(void *data)
{
	u32 i;

	while (!kthread_should_stop()) {
		wait_event_interruptible(enc_wait, kthread_should_stop() || jpege_has_work());
		for (i = 0; i < max_chn && !kthread_should_stop(); i++)
			jpege_work(&chns[i]);
	}
	return 0;
}

/* ---- the calls ---- */

static int chn_lock_any(u32 chn, struct jpege_chn **c)
{
	if (chn >= max_chn) {
		jpeg_err("no channel %u\n", chn);
		return ERR_INVALID_CHN;
	}
	*c = &chns[chn];
	return mutex_lock_interruptible(&(*c)->mutex) ? -ERESTARTSYS : 0;
}

static int chn_lock(u32 chn, struct jpege_chn **c)
{
	int ret = chn_lock_any(chn, c);

	if (!ret && !(*c)->created) {
		mutex_unlock(&(*c)->mutex);
		jpeg_err("channel %u is not created\n", chn);
		return ERR_UNEXIST;
	}
	return ret;
}

static int attr_check(const struct jpege_attr *a)
{
	if (!a->max_w || a->max_w > JPEGE_MAX_W || !a->max_h || a->max_h > JPEGE_MAX_H ||
	    !a->w || a->w > a->max_w || !a->h || a->h > a->max_h ||
	    a->buf_size < a->w * a->h / 5) {
		jpeg_err("bad size: %ux%u, at most %ux%u, buffer %u\n",
			 a->w, a->h, a->max_w, a->max_h, a->buf_size);
		return ERR_ILLEGAL_PARAM;
	}
	return 0;
}

static int jpege_create(u32 chn, const struct jpege_attr *a)
{
	const struct mpp_chn id = { .mod = FY_ID_JPEGE, .chn = chn };
	const char *mmz = NULL;
	struct jpege_queues *q;
	struct jpege_chn *c;
	u32 phys;
	int ret;

	if (chn >= max_chn)
		return ERR_INVALID_CHN;
	ret = attr_check(a);
	if (ret)
		return ret;
	ret = chn_lock_any(chn, &c);
	if (ret)
		return ret;
	if (!jpege_up) {
		ret = ERR_NOTREADY;
		goto out;
	}
	if (c->created) {
		jpeg_err("channel %u exists\n", chn);
		ret = ERR_EXIST;
		goto out;
	}
	if (Sys_GetChanMMzName(&id, &mmz)) {
		ret = ERR_NOT_CONFIG;
		goto out;
	}

	ret = ERR_NOMEM;
	q = kvzalloc(sizeof(*q), GFP_KERNEL);
	if (!q)
		goto out;
	phys = CMPI_MmzMalloc(mmz, "jpeged", a->buf_size);
	if (!phys) {
		jpeg_err("no memory for a buffer of %u bytes\n", a->buf_size);
		kvfree(q);
		goto out;
	}

	c->attr = *a;
	c->param.qfactor = JPEGE_DEF_QFACTOR;
	c->param.mcu_per_ecs = 0;
	JPEG_MakeTables(JPEGE_DEF_QFACTOR, c->param.luma, c->param.cb);
	memcpy(c->param.cr, c->param.cb, sizeof(c->param.cr));
	memset(&c->crop, 0, sizeof(c->crop));
	memset(&c->stats, 0, sizeof(c->stats));
	c->max_streams = JPEGE_DEF_MAX_STREAMS;
	c->q = q;
	c->buf_phys = phys;
	streams_reset(c);
	WRITE_ONCE(c->created, true);
	ret = 0;
out:
	mutex_unlock(&c->mutex);
	return ret;
}

/* Call with the mutex held */
static void jpege_free(struct jpege_chn *c)
{
	pics_drop(c);
	last_stats = c->stats;
	last_chn = c - chns;
	WRITE_ONCE(c->created, false);
	streams_reset(c);
	CMPI_MmzFree(c->buf_phys, NULL);
	kvfree(c->q);
	c->q = NULL;
	wake_up_all(&c->wait);
}

static int jpege_destroy(u32 chn)
{
	struct jpege_chn *c;
	int ret = chn_lock_any(chn, &c);

	if (ret)
		return ret;
	if (!c->created)
		ret = ERR_EXIST;	/* as Molchip's */
	else if (c->receiving)
		ret = ERR_NOT_PERM;
	else
		jpege_free(c);
	mutex_unlock(&c->mutex);
	return ret;
}

static int jpege_reset(u32 chn)
{
	struct jpege_chn *c;
	int ret = chn_lock(chn, &c);

	if (ret)
		return ret;
	if (c->receiving || c->counted) {
		jpeg_err("channel %u: stop it before the reset\n", chn);
		ret = ERR_NOT_PERM;
	} else {
		pics_drop(c);
		streams_reset(c);
		memset(&c->stats, 0, sizeof(c->stats));
	}
	mutex_unlock(&c->mutex);
	return ret;
}

/* For cnt pictures, or 0 until it is stopped */
static int jpege_start(u32 chn, u32 cnt)
{
	struct jpege_chn *c;
	int ret = chn_lock(chn, &c);

	if (ret)
		return ret;
	spin_lock_bh(&c->lock);
	if (c->receiving && !cnt) {
		;	/* started already */
	} else if (c->receiving || c->counted) {
		ret = ERR_NOT_PERM;
	} else {
		c->receiving = true;
		c->counted = cnt;
		c->recv_left = cnt;
		c->enc_left = cnt;
	}
	spin_unlock_bh(&c->lock);
	mutex_unlock(&c->mutex);
	wake_up(&enc_wait);
	return ret;
}

static int jpege_stop(u32 chn)
{
	struct jpege_chn *c;
	int ret = chn_lock_any(chn, &c);

	if (ret)
		return ret;
	if (c->created)
		pics_drop(c);
	else
		ret = ERR_UNEXIST;
	mutex_unlock(&c->mutex);
	return ret;
}

static int jpege_set_attr(u32 chn, const struct jpege_attr *a)
{
	struct jpege_chn *c;
	int ret;

	if (chn >= max_chn)
		return ERR_INVALID_CHN;
	ret = attr_check(a);
	if (ret)
		return ret;
	ret = chn_lock(chn, &c);
	if (ret)
		return ret;
	if (c->receiving || c->counted) {
		ret = ERR_NOT_PERM;
	} else if (a->max_w != c->attr.max_w || a->max_h != c->attr.max_h) {
		jpeg_err("channel %u: the largest size cannot change\n", chn);
		ret = ERR_ILLEGAL_PARAM;
	} else {
		c->attr.w = a->w;
		c->attr.h = a->h;
	}
	mutex_unlock(&c->mutex);
	return ret;
}

static int jpege_set_param(u32 chn, const struct jpege_param *p)
{
	struct jpege_chn *c;
	int ret;

	if (chn >= max_chn)
		return ERR_INVALID_CHN;
	if (p->qfactor < 1 || p->qfactor > 99) {
		jpeg_err("quality %u is not in [1, 99]\n", p->qfactor);
		return ERR_ILLEGAL_PARAM;
	}
	ret = chn_lock(chn, &c);
	if (ret)
		return ret;
	c->param = *p;
	/* 50 is for the caller's own tables */
	if (p->qfactor != 50)
		JPEG_MakeTables(p->qfactor, c->param.luma, c->param.cb);
	memcpy(c->param.cr, c->param.cb, sizeof(c->param.cr));
	mutex_unlock(&c->mutex);
	return 0;
}

static int crop_check(const struct jpege_chn *c, const struct jpege_crop *r)
{
	if (!r->enable)
		return 0;
	if (r->enable > 1 || r->x < 0 || r->x % 16 || r->y < 0 || r->y % 2 ||
	    (r->x && r->w % 16) || (r->y && r->h % 16) ||
	    (u64)r->x + r->w > c->attr.w || (u64)r->y + r->h > c->attr.h) {
		jpeg_err("bad crop: %u, %d,%d %ux%u\n", r->enable, r->x, r->y, r->w, r->h);
		return ERR_ILLEGAL_PARAM;
	}
	return 0;
}

static int jpege_set_crop(u32 chn, const struct jpege_crop *r)
{
	struct jpege_chn *c;
	int ret = chn_lock(chn, &c);

	if (ret)
		return ret;
	ret = crop_check(c, r);
	if (!ret)
		c->crop = *r;
	mutex_unlock(&c->mutex);
	return ret;
}

static int jpege_send(u32 chn, const struct video_frame_info *f)
{
	struct jpege_chn *c;
	int ret;

	if (chn >= max_chn)
		return ERR_INVALID_CHN;
	c = &chns[chn];
	if (!READ_ONCE(c->receiving))
		return ERR_NOTREADY;
	c->stats.sent++;
	ret = pic_check(c, f);
	if (!ret)
		ret = pic_check_room(f);
	if (ret)
		return ret;
	return pic_queue(c, f, false);
}

static int jpege_get_stream(u32 chn, struct jpege_stream_info *info)
{
	struct jpege_stream *s;
	struct jpege_chn *c;
	int timeout = info->timeout;
	int ret = chn_lock(chn, &c);

	if (ret)
		return ret;
	c->stats.asked++;
	mutex_unlock(&c->mutex);

	if (timeout == -1)
		wait_event_interruptible(c->wait, streams_ready(c) || !READ_ONCE(c->created));
	else if (timeout > 0)
		wait_event_interruptible_timeout(c->wait, streams_ready(c) ||
						 !READ_ONCE(c->created),
						 msecs_to_jiffies(timeout));

	ret = chn_lock_any(chn, &c);
	if (ret)
		return ret;
	if (c->created && streams_ready(c)) {
		s = stream_at(c, c->stream_got);
		WRITE_ONCE(c->stream_got, c->stream_got + 1);
		c->stats.got++;
		*info = (struct jpege_stream_info) {
			.phys = s->phys, .len = s->len, .pts = s->pts, .frame_end = 1,
		};
	} else {
		ret = ERR_BUF_EMPTY;
	}
	mutex_unlock(&c->mutex);
	/* It may have waited for fewer streams */
	if (!ret)
		wake_up(&enc_wait);
	return ret;
}

static int jpege_release_stream(u32 chn, const struct jpege_stream_info *info)
{
	struct jpege_chn *c;
	int ret = chn_lock_any(chn, &c);

	if (ret)
		return ret;
	if (c->created && stream_release(c, info->phys)) {
		c->stats.released++;
		wake_up(&enc_wait);
	} else {
		jpeg_err("channel %u: no stream at 0x%08x is out\n", chn, info->phys);
		ret = ERR_ILLEGAL_PARAM;
	}
	mutex_unlock(&c->mutex);
	return ret;
}

/* Those that read or set a value of the channel */
static int jpege_value(u32 chn, unsigned int cmd, void *arg)
{
	struct jpege_chn *c;
	int ret = chn_lock(chn, &c);

	if (ret)
		return ret;
	switch (cmd) {
	case JPEGE_IOC_QUERY:
		*(struct jpege_status *)arg = (struct jpege_status) {
			.pics = c->pic_cnt,
			.left_bytes = c->left_bytes,
			.streams = streams_ready(c),
			.packs = !!streams_ready(c),
			.recv_left = c->recv_left,
			.enc_left = c->enc_left,
		};
		break;
	case JPEGE_IOC_GET_ATTR:
		*(struct jpege_attr *)arg = c->attr;
		break;
	case JPEGE_IOC_SET_MAX:
		WRITE_ONCE(c->max_streams, *(u32 *)arg);
		wake_up(&enc_wait);
		break;
	case JPEGE_IOC_GET_MAX:
		*(u32 *)arg = c->max_streams;
		break;
	case JPEGE_IOC_GET_BUF:
		/* libmpi maps it itself */
		*(struct jpege_buf_info *)arg = (struct jpege_buf_info) {
			.phys = c->buf_phys, .size = c->attr.buf_size,
		};
		break;
	case JPEGE_IOC_GET_PARAM:
		*(struct jpege_param *)arg = c->param;
		break;
	case JPEGE_IOC_GET_CROP:
		*(struct jpege_crop *)arg = c->crop;
		break;
	}
	mutex_unlock(&c->mutex);
	return 0;
}

static u32 file_chn(const struct file *file)
{
	return (unsigned long)file->private_data & 0xffff;
}

static bool file_has_chn(const struct file *file)
{
	return ((unsigned long)file->private_data & 0xffff0000) == JPEGE_FILE_MAGIC;
}

static int jpege_do_ioctl(struct file *file, unsigned int cmd, void *arg)
{
	u32 chn = file_chn(file), val;

	switch (cmd) {
	case JPEGE_IOC_SET_CHN:
		val = *(u32 *)arg;
		if (val >= max_chn)
			return ERR_INVALID_CHN;
		file->private_data = (void *)(unsigned long)(JPEGE_FILE_MAGIC | val);
		return 0;
	case JPEGE_IOC_CREATE:
		return jpege_create(chn, arg);
	case JPEGE_IOC_START_EX:
		val = *(u32 *)arg;
		if (chn >= max_chn)
			return ERR_INVALID_CHN;
		if ((s32)val < 1)
			return ERR_ILLEGAL_PARAM;
		return jpege_start(chn, val);
	case JPEGE_IOC_SET_ATTR:
		return jpege_set_attr(chn, arg);
	case JPEGE_IOC_GET_STREAM:
		return jpege_get_stream(chn, arg);
	case JPEGE_IOC_RELEASE:
		return jpege_release_stream(chn, arg);
	case JPEGE_IOC_SEND:
		return jpege_send(chn, arg);
	case JPEGE_IOC_SET_PARAM:
		return jpege_set_param(chn, arg);
	case JPEGE_IOC_SET_CROP:
		return jpege_set_crop(chn, arg);
	case JPEGE_IOC_SET_THRESH:
		val = *(u32 *)arg;
		if (val < 15 || val > 100)
			return ERR_ILLEGAL_PARAM;
		WRITE_ONCE(buf_threshold, val);
		wake_up(&enc_wait);
		return 0;
	case JPEGE_IOC_GET_THRESH:
		*(u32 *)arg = buf_threshold;
		return 0;
	default:
		return jpege_value(chn, cmd, arg);
	}
}

long jpege_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	u32 chn = file_chn(file), val;

	switch (cmd) {
	/* libmpi passes no address with these, whatever their numbers say */
	case JPEGE_IOC_DESTROY:
		return jpege_destroy(chn);
	case JPEGE_IOC_RESET:
		return jpege_reset(chn);
	case JPEGE_IOC_START:
		return jpege_start(chn, 0);
	case JPEGE_IOC_STOP:
		return jpege_stop(chn);
	case JPEGE_IOC_SET_PRIO:
	case JPEGE_IOC_GET_PRIO:
		return ERR_NOT_SUPPORT;
	case JPEGE_IOC_CLEAR_CHN:
		if (get_user(val, (u32 __user *)arg))
			return -EFAULT;
		if (val >= max_chn)
			return ERR_INVALID_CHN;
		file->private_data = (void *)(JPEGE_FILE_MAGIC | JPEGE_FILE_NO_CHN);
		return 0;
	case JPEGE_IOC_CREATE:
	case JPEGE_IOC_START_EX:
	case JPEGE_IOC_QUERY:
	case JPEGE_IOC_SET_ATTR:
	case JPEGE_IOC_GET_ATTR:
	case JPEGE_IOC_GET_STREAM:
	case JPEGE_IOC_RELEASE:
	case JPEGE_IOC_SEND:
	case JPEGE_IOC_SET_MAX:
	case JPEGE_IOC_GET_MAX:
	case JPEGE_IOC_GET_BUF:
	case JPEGE_IOC_SET_PARAM:
	case JPEGE_IOC_GET_PARAM:
	case JPEGE_IOC_SET_CHN:
	case JPEGE_IOC_SET_CROP:
	case JPEGE_IOC_GET_CROP:
	case JPEGE_IOC_SET_THRESH:
	case JPEGE_IOC_GET_THRESH:
		return CMPI_UserCopy(file, cmd, arg, jpege_do_ioctl);
	default:
		return FY_FAILURE;
	}
}

__poll_t jpege_poll(struct file *file, poll_table *wait)
{
	struct jpege_chn *c;

	if (!file_has_chn(file) || file_chn(file) >= max_chn)
		return 0;
	c = &chns[file_chn(file)];
	poll_wait(file, &c->wait, wait);
	return streams_ready(c) || !READ_ONCE(c->created) ? EPOLLIN | EPOLLRDNORM : 0;
}

static void jpege_close_chn(struct jpege_chn *c)
{
	mutex_lock(&c->mutex);
	if (c->created)
		jpege_free(c);
	mutex_unlock(&c->mutex);
}

/* The channel goes with the file that has it */
void jpege_release(struct file *file)
{
	if (file_has_chn(file) && file_chn(file) < max_chn)
		jpege_close_chn(&chns[file_chn(file)]);
}

/* ---- /proc/umap/jpeged ---- */

static struct jpege_chn *created_from(u32 *i)
{
	for (; *i < max_chn; (*i)++)
		if (chns[*i].created)
			return &chns[*i];
	return NULL;
}

#define for_each_created(i, c)						\
	for ((i) = 0; ((c) = created_from(&(i))); (i)++)

static void title(struct seq_file *m, const char *name, int width)
{
	int n = width - 5 - strlen(name);

	seq_printf(m, "-----%s", name);
	while (n-- > 0)
		seq_putc(m, '-');
	seq_putc(m, '\n');
}

static void show_pics(struct seq_file *m, u32 chn, const struct jpege_stats *s)
{
	seq_printf(m, "%8u%12u%12u%12u%12u%12u%12u", chn, s->sent, s->queued, s->stopped,
		   s->pics_full, s->bad, s->bad_size);
}

static void show_streams_head(struct seq_file *m)
{
	seq_putc(m, '\n');
	title(m, "JPEGE STREAM STATE", 103);
	seq_printf(m, "%8s%12s%12s%12s%12s%12s%12s%12s%12s%12s%12s%12s\n", "ID", "PicCoded",
		   "PicDisc", "FreeCnt", "BusyCnt", "UserCnt", "UserGet", "UserRls",
		   "GetTimes", "BufFull", "QueFull", "StBufOvf");
}

static void show_streams(struct seq_file *m, u32 chn, const struct jpege_stats *s,
			 u32 free, u32 busy)
{
	seq_printf(m, "%8u%12u%12u%12u%12u%12u%12u%12u%12u%12u%12u%12u\n", chn, s->coded,
		   s->failed, free, busy, s->got - s->released, s->got, s->released,
		   s->asked, s->buf_full, s->streams_full, s->again);
}

static int jpege_show(struct seq_file *m, void *v)
{
	struct jpege_chn *c;
	bool any = false;
	u32 i;

	seq_puts(m, "\n[JPEGE] Version:[openfullhan]\n\n\n");
	title(m, "ATTRIBUTE1", 103);
	seq_printf(m, "%8s%12s%12s%12s%12s%12s%12s%12s%12s%12s%12s%12s\t\n", "ID", "MaxWidth",
		   "MaxHeight", "Width", "Height", "BufSize", "Prio", "SrcFr", "TarFr",
		   "MaxChnNum", "Qfactor", "Thresh");
	for_each_created(i, c) {
		any = true;
		seq_printf(m, "%8u%12u%12u%12u%12u%12u%12u%12u%12u%12u%12u%12u\t\n", i,
			   c->attr.max_w, c->attr.max_h, c->attr.w, c->attr.h,
			   c->attr.buf_size, 0, 0, 0, max_chn, c->param.qfactor,
			   buf_threshold);
	}

	seq_putc(m, '\n');
	title(m, "JPEGE CHN RECEIVE STAT", 105);
	seq_printf(m, "%8s%12s%12s%12s%12s\n", "ID", "Start", "StartEx", "RecvLeft", "EncLeft");
	for_each_created(i, c)
		seq_printf(m, "%8u%12u%12u%12u%12u\n", i, c->receiving, c->counted,
			   c->recv_left, c->enc_left);

	seq_putc(m, '\n');
	title(m, "JPEGE SEND INFO", 105);
	seq_printf(m, "%8s%12s%12s%12s%12s%12s%12s%12s\n", "ID", "SendSum", "SendOk", "Stop",
		   "Full", "InfoErr", "SizeErr", "PadCnt");
	for_each_created(i, c) {
		show_pics(m, i, &c->stats);
		seq_printf(m, "%12u\n", c->stats.padded);
	}

	seq_putc(m, '\n');
	title(m, "JPEGE PIC QUEUE STATE", 105);
	seq_printf(m, "%8s%8s%8s\n", "ID", "Free", "Busy");
	for_each_created(i, c)
		seq_printf(m, "%8u%8u%8u\n", i, JPEGE_PICS - c->pic_cnt, c->pic_cnt);

	seq_putc(m, '\n');
	show_streams_head(m);
	for_each_created(i, c)
		show_streams(m, i, &c->stats, JPEGE_STREAMS - c->stream_cnt, c->stream_cnt);

	seq_putc(m, '\n');
	title(m, "STREAM BUFFER STATUS", 103);
	seq_printf(m, "%8s\t%9s\t%9s\t%9s\t%9s\t%9s\t%9s\t%9s\t\n", "ID", "Base", "Rd", "Wr",
		   "BufLen", "FreeLen", "StrmCnt", "MaxStrm");
	for_each_created(i, c)
		seq_printf(m, "%8u\t0x%08x\t0x%08x\t0x%08x\t%9u\t%9u\t%9u\t%9u\t\n", i,
			   c->buf_phys, c->buf_rd, c->buf_wr, c->attr.buf_size,
			   c->attr.buf_size - c->left_bytes, streams_ready(c),
			   c->max_streams);

	if (any)
		return 0;
	seq_puts(m, "\n\n#####Last Channel Stats####################\n\n");
	title(m, "JPEGE SEND INFO", 105);
	seq_printf(m, "%8s%12s%12s%12s%12s%12s%12s\n", "ID", "SendSum", "SendOk", "Stop",
		   "Full", "InfoErr", "SizeErr");
	show_pics(m, last_chn, &last_stats);
	seq_puts(m, "\n\n");
	show_streams_head(m);
	show_streams(m, last_chn, &last_stats, 0, 0);
	return 0;
}

/* ---- the module ---- */

static int jpege_init(void *data)
{
	struct bind_receiver_info recv = {
		.mod = FY_ID_JPEGE,
		.max_dev = 1,
		.max_chn = max_chn,
		.send = jpege_receive,
	};
	int ret;

	ret = SYS_BIND_RegisterReceiver(&recv);
	if (ret)
		return ret;
	enc_task = kthread_run(jpege_thread, NULL, "jpegenc");
	if (IS_ERR(enc_task)) {
		enc_task = NULL;
		SYS_BIND_UnRegisterReceiver(FY_ID_JPEGE);
		return FY_FAILURE;
	}
	buf_threshold = 25;
	WRITE_ONCE(jpege_up, true);
	return 0;
}

static void jpege_exit(void)
{
	u32 i;

	/* jpege_create() looks at it with the channel's mutex held */
	WRITE_ONCE(jpege_up, false);
	SYS_BIND_UnRegisterReceiver(FY_ID_JPEGE);
	for (i = 0; i < max_chn; i++)
		jpege_close_chn(&chns[i]);
	kthread_stop(enc_task);
	enc_task = NULL;
}

static u32 jpege_ver(void)
{
	return FY_VERSION_MAGIC;
}

static struct umap_module jpege_module = {
	.owner		= THIS_MODULE,
	.name		= "jpeged",
	.id		= FY_ID_JPEGE,
	.init		= jpege_init,
	.exit		= jpege_exit,
	.ver_checker	= jpege_ver,
};

int jpege_register(u32 max)
{
	u32 i;

	max_chn = max;
	for (i = 0; i < max; i++) {
		mutex_init(&chns[i].mutex);
		spin_lock_init(&chns[i].lock);
		init_waitqueue_head(&chns[i].wait);
	}
	if (CMPI_RegisterModule(&jpege_module))
		return -EBUSY;
	if (!CMPI_CreateProc("jpeged", jpege_show, NULL)) {
		CMPI_UnRegisterModule(FY_ID_JPEGE);
		return -ENOMEM;
	}
	return 0;
}

void jpege_unregister(void)
{
	CMPI_RemoveProc("jpeged");
	CMPI_UnRegisterModule(FY_ID_JPEGE);
}
