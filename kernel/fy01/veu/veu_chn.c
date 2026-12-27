// SPDX-License-Identifier: GPL-2.0
/*
 * The encoder's channels: their memory, life and settings, the pictures that
 * come in and the streams that go out.
 */
#include <linux/mm.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "veu.h"
#include "video_frame.h"

struct veu_chn veu_chns[VEU_MAX_CHN];
struct veu_common veu_common;
DEFINE_MUTEX(veu_mutex);

/* ---- the calls, as libmpi makes them ---- */

struct common_query {
	u32 size;			/* out */
	u32 modes;
	struct {
		u32 w, h;
		u32 chns;
		u32 buf_size;
	} mode[8];
	u32 dynamic;			/* stream buffers in the channels' memory */
	u32 only_h265;
};
static_assert(sizeof(struct common_query) == 0x90);

struct common_set {
	u32 phys;
	u32 user;
	u32 size;
	u32 used;
	u32 dynamic;
};

struct chn_query {
	u32 chn;
	u32 size;			/* out */
	u32 w, h;
	u32 smart;
	u32 mode;
	u32 buf_size;
};

struct chn_set {
	u32 chn;
	u32 phys;
	u32 user;
	u32 size;
	u32 w, h;
	u32 smart;
	u32 mode;
};

struct veu_status {
	u32 waiting;
	u32 in_gop;
	u32 lost;
	u32 unknown3;
	u32 ready;
	u32 unknown5, unknown6;
	u32 last_qp;
	u32 unknown8;
	u32 rate;			/* bytes a second */
};

struct veu_user_pic {
	u32 w, h;
	u32 unknown2;
	u32 luma, chroma;
	u32 unknown5[9];
	u64 pts;
	u32 unknown16[4];
};
static_assert(sizeof(struct veu_user_pic) == 0x50);
static_assert(offsetof(struct veu_user_pic, pts) == 0x38);

struct veu_user_data {
	u32 chn;
	u32 len;
	u32 ptr;
};

/* The SDK's VENC_PACK_S and VENC_STREAM_S */
struct venc_pack {
	u32 phys;
	u32 user;
	u32 len;
	u32 pad;
	u64 pts;
	u32 frame_end;
	u32 type;
	u32 zeros;
	u32 data_num;
	u32 info[24];
};
static_assert(sizeof(struct venc_pack) == 136);

struct venc_stream {
	u32 packs;			/* user space address */
	u32 pack_cnt;
	u32 seq;
	u32 bytes;
	u32 blocks[VEU_BLOCK_KINDS + 4];	/* and more, which the codecs have elsewhere */
	u32 pad;
	u32 residual_bits, head_bits;
	u32 madi, madp;
	u32 distortion[2];
	u32 ctus;
	u32 more[69];
};
static_assert(sizeof(struct venc_stream) == 0x178);

#define VEU_IOC_CREATE		_IOW('E', 0x00, struct veu_attr)
#define VEU_IOC_DESTROY		_IOW('E', 0x01, u32)
#define VEU_IOC_RESET		_IO('E', 0x02)
#define VEU_IOC_START		_IOW('E', 0x03, u32)
#define VEU_IOC_START_EX	_IOW('E', 0x04, u32)
#define VEU_IOC_STOP		_IOW('E', 0x05, u32)
#define VEU_IOC_QUERY		_IOR('E', 0x06, struct veu_status)
#define VEU_IOC_SET_ATTR	_IOW('E', 0x07, struct veu_attr)
#define VEU_IOC_GET_ATTR	_IOWR('E', 0x08, struct veu_attr)
#define VEU_IOC_GET_STREAM	_IOWR('E', 0x09, struct venc_stream)
#define VEU_IOC_RELEASE		_IOW('E', 0x0a, struct venc_stream)
#define VEU_IOC_USER_DATA	_IOW('E', 0x0b, struct veu_user_data)
#define VEU_IOC_SEND		_IOW('E', 0x0c, struct veu_user_pic)
#define VEU_IOC_SEND_EX		_IOW('E', 0x0d, u32[24])
#define VEU_IOC_SET_MAX		_IOWR('E', 0x0e, u32)
#define VEU_IOC_GET_MAX		_IOWR('E', 0x0f, u32)
#define VEU_IOC_REQUEST_IDR	_IOW('E', 0x10, u32)
#define VEU_IOC_SET_ROI		_IOW('E', 0x11, u32[9])
#define VEU_IOC_GET_ROI		_IOWR('E', 0x12, u32[9])
#define VEU_IOC_SET_ROI_EX	_IOW('E', 0x13, u32[22])
#define VEU_IOC_GET_ROI_EX	_IOWR('E', 0x14, u32[22])
#define VEU_IOC_SET_DBLK	_IOW('E', 0x15, u32[4])
#define VEU_IOC_GET_DBLK	_IOR('E', 0x16, u32[4])
#define VEU_IOC_SET_H264_VUI	_IOW('E', 0x17, u32[8])
#define VEU_IOC_GET_H264_VUI	_IOR('E', 0x18, u32[8])
#define VEU_IOC_SET_H265_VUI	_IOW('E', 0x19, u32[10])
#define VEU_IOC_GET_H265_VUI	_IOR('E', 0x1a, u32[10])
#define VEU_IOC_SET_FPS		_IOW('E', 0x1b, u32[3])
#define VEU_IOC_GET_FPS		_IOR('E', 0x1c, u32[3])
#define VEU_IOC_SET_REF		_IOW('E', 0x1d, u32[4])
#define VEU_IOC_GET_REF		_IOR('E', 0x1e, u32[4])
#define VEU_IOC_SET_SUPER	_IOW('E', 0x1f, u32[6])
#define VEU_IOC_GET_SUPER	_IOR('E', 0x20, u32[6])
#define VEU_IOC_SET_PRIO	_IOW('E', 0x21, u32)
#define VEU_IOC_GET_PRIO	_IOR('E', 0x22, u32)
#define VEU_IOC_SET_REFRESH	_IOW('E', 0x23, u32[6])
#define VEU_IOC_GET_REFRESH	_IOWR('E', 0x24, u32[6])
#define VEU_IOC_ADV_SMART	_IOW('E', 0x25, u32)
#define VEU_IOC_27		_IO('E', 0x27)
#define VEU_IOC_SET_DBLK2	_IOW('E', 0x4b, u32[4])
#define VEU_IOC_GET_DBLK2	_IOR('E', 0x4c, u32[4])

#define VEU_IOC_COMMON_SET	_IOWR('T', 0x00, struct common_set)
#define VEU_IOC_COMMON_QUERY	_IOWR('T', 0x01, struct common_query)
#define VEU_IOC_CHN_QUERY	_IOWR('T', 0x02, struct chn_query)
#define VEU_IOC_CHN_SET		_IOWR('T', 0x03, struct chn_set)

#define VEU_ARG_MAX		0x178

void veu_chn_setup(void)
{
	u32 i;

	for (i = 0; i < VEU_MAX_CHN; i++) {
		veu_chns[i].id = i;
		mutex_init(&veu_chns[i].mutex);
		spin_lock_init(&veu_chns[i].lock);
		init_waitqueue_head(&veu_chns[i].wait);
		init_completion(&veu_chns[i].ask.done);
	}
}

/* ---- media memory ---- */

/*
 * Map a whole block. The mapping is uncached, so there is nothing to flush; and
 * mmz keeps a block that is mapped, also when its program frees it or dies.
 */
static int map_block(struct veu_mem **out, u32 phys, u32 user, u32 size)
{
	fyl_mmb_t *mmb = fyl_mmb_getby_phys(phys);
	struct veu_mem *m;
	void *virt;

	if (!mmb || phys % 1024 || size > mmb->length)
		return ERR_ILLEGAL_PARAM;
	m = kzalloc_obj(*m);
	if (!m)
		return ERR_NOMEM;
	virt = fyl_mmb_map2kern(mmb);
	if (!virt) {
		kfree(m);
		return ERR_NOMEM;
	}
	*m = (struct veu_mem) {
		.phys = phys, .user = user, .size = size, .mmb = mmb,
		.virt = (void __force __iomem *)virt,
	};
	kref_init(&m->ref);
	*out = m;
	return 0;
}

struct veu_mem *veu_mem_get(struct veu_mem *m)
{
	kref_get(&m->ref);
	return m;
}

static void unmap_block(struct kref *ref)
{
	struct veu_mem *m = container_of(ref, struct veu_mem, ref);

	fyl_mmb_unmap(m->mmb);
	kfree(m);
}

void veu_mem_put(struct veu_mem *m)
{
	if (m)
		kref_put(&m->ref, unmap_block);
}

/* How much of the media memory at phys belongs to one block */
static u32 media_room(u32 phys)
{
	unsigned long offset;
	fyl_mmb_t *mmb = fyl_mmb_getby_phys_2(phys, &offset);

	return mmb && offset < mmb->length ? mmb->length - offset : 0;
}

static bool size_ok(u32 w, u32 h, u32 max_w, u32 max_h)
{
	if (w > VEU_MAX_W || h > VEU_MAX_H)
		return false;
	w = ALIGN(w, 16);
	h = ALIGN(h, 16);
	return w >= VEU_MIN_W && h >= VEU_MIN_H && w <= max_w && h <= max_h;
}

static bool buf_size_ok(u32 size)
{
	return size >= 32 * 1024 && size <= 16 * 1024 * 1024;
}

static int common_query(struct common_query *q)
{
	u32 size = q->only_h265 ? 0 : VEU_ENTROPY_SIZE, i, buf;
	u64 sum = 0;

	if (q->dynamic > 1)
		return ERR_ILLEGAL_PARAM;
	/* libmpi leaves the sizes out if the channels bring their own memory */
	if (!q->dynamic) {
		if (!q->modes || q->modes > ARRAY_SIZE(q->mode))
			return ERR_ILLEGAL_PARAM;
		for (i = 0; i < q->modes; i++) {
			if (!size_ok(q->mode[i].w, q->mode[i].h, VEU_MAX_W, VEU_MAX_H) ||
			    !q->mode[i].chns || q->mode[i].chns > VEU_MAX_CHN)
				return ERR_ILLEGAL_PARAM;
			buf = q->mode[i].buf_size ?: q->mode[i].w * q->mode[i].h * 3 / 4;
			sum += (u64)q->mode[i].chns * (buf + 1024);
		}
	}
	if (sum > SZ_1G)
		return ERR_ILLEGAL_PARAM;
	q->size = size + sum;
	veu_common.asked_h265 = q->only_h265;
	veu_common.known = true;
	return 0;
}

static bool any_created(void)
{
	u32 i;

	for (i = 0; i < VEU_MAX_CHN; i++)
		if (veu_chns[i].created)
			return true;
	return false;
}

static int common_set(const struct common_set *s)
{
	struct veu_mem *mem = NULL;
	int ret;

	if (!veu_common.known)
		return ERR_NOT_INIT;
	if (s->dynamic > 1)
		return ERR_ILLEGAL_PARAM;
	/*
	 * Each program that uses libmpi brings some. Its channels share what the
	 * first one brought, which stays as long as the driver has it mapped.
	 */
	if (any_created())
		return 0;
	if (s->size) {
		ret = map_block(&mem, s->phys, s->user, s->size);
		if (ret)
			return ret;
	}
	veu_mem_put(veu_common.mem);
	veu_common.mem = mem;
	veu_common.in_common = !s->dynamic;
	veu_common.only_h265 = veu_common.asked_h265;
	return 0;
}

/*
 * Smart channels have a second reference of their own. Together with the
 * reference modes little is known of what the hardware wants.
 */
static bool smart_ok(u32 smart, u32 mode)
{
	return !smart || !mode;
}

static int chn_query(struct chn_query *q)
{
	struct veu_layout l;

	if (q->chn >= veu_max_chn)
		return ERR_INVALID_CHN;
	if (!smart_ok(q->smart, q->mode))
		return ERR_NOT_SUPPORT;
	if (!size_ok(q->w, q->h, VEU_MAX_W, VEU_MAX_H) || q->mode > 2 ||
	    !buf_size_ok(q->buf_size))
		return ERR_ILLEGAL_PARAM;
	veu_layout(&l, q->w, q->h, q->smart || q->mode == 2, veu_common.in_common ? 0 : q->buf_size + 1024);
	q->size = l.size;
	return 0;
}

static int chn_set(const struct chn_set *s)
{
	struct veu_chn *c;
	struct veu_layout l;
	int ret;

	if (s->chn >= veu_max_chn)
		return ERR_INVALID_CHN;
	if (!s->phys)
		return ERR_NULL_PTR;
	if (!smart_ok(s->smart, s->mode))
		return ERR_NOT_SUPPORT;
	if (!size_ok(s->w, s->h, VEU_MAX_W, VEU_MAX_H) || s->mode > 2)
		return ERR_ILLEGAL_PARAM;
	veu_layout(&l, s->w, s->h, s->smart || s->mode == 2, 0);
	if (s->size < l.size)
		return ERR_ILLEGAL_PARAM;

	c = &veu_chns[s->chn];
	mutex_lock(&c->mutex);
	if (c->mem) {
		ret = ERR_EXIST;
	} else {
		ret = map_block(&c->mem, s->phys, s->user, s->size);
		c->mem_w = ALIGN(s->w, 16);
		c->mem_h = ALIGN(s->h, 16);
		c->mem_mode = s->mode;
		c->mem_smart = s->smart;
	}
	mutex_unlock(&c->mutex);
	return ret;
}

static int do_mem_ioctl(struct file *file, unsigned int cmd, void *arg)
{
	int ret;

	mutex_lock(&veu_mutex);
	switch (cmd) {
	case VEU_IOC_COMMON_SET:
		ret = common_set(arg);
		break;
	case VEU_IOC_COMMON_QUERY:
		ret = common_query(arg);
		break;
	case VEU_IOC_CHN_QUERY:
		ret = chn_query(arg);
		break;
	default:
		ret = chn_set(arg);
		break;
	}
	mutex_unlock(&veu_mutex);
	return ret;
}

long veu_mem_ioctl(unsigned int cmd, unsigned long arg)
{
	switch (cmd) {
	case VEU_IOC_COMMON_SET:
	case VEU_IOC_COMMON_QUERY:
	case VEU_IOC_CHN_QUERY:
	case VEU_IOC_CHN_SET:
		return arg ? CMPI_UserCopy(NULL, cmd, arg, do_mem_ioctl) : ERR_NULL_PTR;
	default:
		return -ENOIOCTLCMD;
	}
}

/*
 * A stream buffer in the common memory: the first gap between those of the
 * other channels. With veu_mutex held.
 */
static int static_buffer(struct veu_chn *c, u32 size)
{
	u32 at = veu_common.only_h265 ? 0 : VEU_ENTROPY_SIZE, i;
	bool again;

	size = ALIGN(size, 1024) + 1024;
	do {
		again = false;
		for (i = 0; i < VEU_MAX_CHN; i++) {
			struct veu_chn *o = &veu_chns[i];
			u32 end = o->static_off + ALIGN(o->attr.buf_size, 1024) + 1024;

			if (o != c && o->created && o->strm_mem == veu_common.mem &&
			    at < end && at + size > o->static_off) {
				at = end;
				again = true;
			}
		}
	} while (again);
	if (!veu_common.mem || at + size > veu_common.mem->size)
		return ERR_STRM_NOMEM;
	c->static_off = at;
	return 0;
}

/* ---- attributes ---- */

enum { RC_CBR = 1, RC_VBR, RC_AVBR, RC_FIXQP = 5, RC_H265 = 6 };

/* Frames for some seconds may stand for a rate below one */
static u32 fps_of(u32 v)
{
	return v >> 16 ? max((v & 0xffff) / (v >> 16), 1u) : v;
}

static int rc_config(const struct veu_attr *a, struct vrc_cfg *rc)
{
	const u32 *v = a->rc;
	u32 mode = a->rc_mode;

	if (a->codec == VEU_CODEC_H265) {
		if (mode <= RC_H265)
			return ERR_ILLEGAL_PARAM;
		mode -= RC_H265;
	}
	memset(rc, 0, sizeof(*rc));
	rc->gop = v[0];
	switch (mode) {
	case RC_CBR:
		rc->mode = VRC_CBR;
		rc->src_fps = fps_of(v[2]);
		rc->dst_fps = fps_of(v[3]);
		rc->rate = v[4] / 8;
		rc->p_qp_min = 10;
		rc->p_qp_max = 50;
		rc->i_qp_min = 10;
		rc->i_qp_max = 50;
		rc->fluct = v[5];
		v += 6;
		break;
	case RC_VBR:
	case RC_AVBR:
		rc->mode = mode == RC_VBR ? VRC_VBR : VRC_AVBR;
		rc->src_fps = fps_of(v[2]);
		rc->dst_fps = fps_of(v[3]);
		rc->rate = v[4] / 8;
		rc->p_qp_max = v[5];
		rc->p_qp_min = v[6];
		rc->i_qp_min = v[7];
		rc->i_qp_max = v[8];
		rc->fluct = v[16];
		rc->still_rate = v[17];
		rc->still_qp = v[18];
		if (max(max(v[5], v[6]), max(v[7], v[8])) > VEU_QP_MAX)
			return ERR_ILLEGAL_PARAM;
		v += 9;
		break;
	case RC_FIXQP:
		rc->mode = VRC_FIXQP;
		rc->src_fps = fps_of(v[1]);
		rc->dst_fps = fps_of(v[2]);
		rc->fix_i_qp = v[3];
		rc->fix_p_qp = v[4];
		if (v[3] > VEU_QP_MAX || v[4] > VEU_QP_MAX)
			return ERR_ILLEGAL_PARAM;
		break;
	case RC_VBR + 2:
	case RC_H265:
		return ERR_NOT_SUPPORT;
	default:
		return ERR_ILLEGAL_PARAM;
	}
	if (rc->mode != VRC_FIXQP) {
		rc->init_qp = v[0];
		rc->max_rate = v[1];
		rc->i_max_bytes = v[2] / 8;
		rc->ip_delta = v[3];
		rc->i_prop = v[4];
		rc->p_prop = v[5];
	}
	return rc->src_fps && rc->dst_fps ? 0 : ERR_ILLEGAL_PARAM;
}

static int attr_check(const struct veu_attr *a, struct vrc_cfg *rc)
{
	if (a->codec != VEU_CODEC_H264 && a->codec != VEU_CODEC_H265)
		return ERR_NOT_SUPPORT;
	if (a->profile > 2)
		return ERR_NOT_SUPPORT;
	if (!size_ok(a->max_w, a->max_h, VEU_MAX_W, VEU_MAX_H) ||
	    !size_ok(a->w, a->h, ALIGN(a->max_w, 16), ALIGN(a->max_h, 16)))
		return ERR_ILLEGAL_PARAM;
	return rc_config(a, rc);
}

/* ---- life ---- */

/* Take the waiting pictures out and give them back. With the mutex held. */
static void drop_pics(struct veu_chn *c)
{
	struct veu_pic pic;
	bool more;

	do {
		spin_lock_bh(&c->lock);
		more = c->pic_cnt;
		if (more) {
			pic = c->buf->pics[c->pic_head];
			c->pic_head = (c->pic_head + 1) % VEU_PICS;
			c->pic_cnt--;
		}
		spin_unlock_bh(&c->lock);
		if (more)
			veu_pic_put(&pic);
	} while (more);
}

static void stop(struct veu_chn *c)
{
	spin_lock_bh(&c->lock);
	c->started = false;
	spin_unlock_bh(&c->lock);
	/* poll() has something to say about it */
	wake_up_all(&c->wait);
}

/* With both mutexes held */
static void destroy(struct veu_chn *c)
{
	if (c->created) {
		stop(c);
		drop_pics(c);
		spin_lock_bh(&c->lock);
		c->created = false;
		c->strm_mem = NULL;
		veu_strm_reset(&c->strm);
		spin_unlock_bh(&c->lock);
		kvfree(c->buf);
		c->buf = NULL;
	}
	veu_mem_put(c->mem);
	c->mem = NULL;
}

void veu_chn_destroy(u32 chn)
{
	struct veu_chn *c = &veu_chns[chn];

	mutex_lock(&c->mutex);
	destroy(c);
	mutex_unlock(&c->mutex);
}

/* After the last user: channels and the common memory */
void veu_chn_drop_all(void)
{
	u32 i;

	for (i = 0; i < VEU_MAX_CHN; i++) {
		veu_chn_destroy(i);
		veu_chns[i].priority = 0;
	}
	veu_mem_put(veu_common.mem);
	veu_common.mem = NULL;
	veu_common.known = false;
	veu_common.only_h265 = false;
	veu_common.in_common = false;
}

static void reset_coding(struct veu_chn *c)
{
	c->force_intra = true;
	c->n = 0;
	c->inner = 0;
	c->m = 0;
	c->renewals_known = false;
	c->frame_num = 0;
	c->ctu_key = 0;
}

static int create(struct veu_chn *c, const struct veu_attr *a)
{
	struct vrc_cfg rc;
	struct veu_layout l;
	bool in_common = veu_common.in_common;
	int ret;
	u32 i;

	if (c->created)
		return ERR_EXIST;
	if (!c->mem)
		return ERR_NOT_CONFIG;
	ret = attr_check(a, &rc);
	if (ret)
		return ret;
	if (!buf_size_ok(a->buf_size) || ALIGN(a->max_w, 16) > c->mem_w ||
	    ALIGN(a->max_h, 16) > c->mem_h)
		return ERR_ILLEGAL_PARAM;
	/* The H.264 entropy coder works there */
	if (a->codec == VEU_CODEC_H264 &&
	    (veu_common.only_h265 || !veu_common.mem || veu_common.mem->size < VEU_ENTROPY_SIZE))
		return ERR_NOMEM;
	veu_layout(&l, c->mem_w, c->mem_h, c->mem_smart || c->mem_mode == 2,
		   in_common ? 0 : a->buf_size);
	if (l.size > c->mem->size)
		return ERR_STRM_NOMEM;
	if (in_common) {
		ret = static_buffer(c, a->buf_size);
		if (ret)
			return ret;
	}
	c->buf = kvzalloc(sizeof(*c->buf), GFP_KERNEL);
	if (!c->buf)
		return ERR_NOMEM;

	c->attr = *a;
	c->layout = l;
	c->strm_mem = in_common ? veu_common.mem : c->mem;
	c->smart = c->mem_smart;
	vrc_init(&c->rc, &rc);
	for (i = 0; i < VEU_ROIS; i++)
		c->roi[i] = (struct veu_roi) { .abs_qp = 1 };
	memset(&c->dblk, 0, sizeof(c->dblk));
	memset(&c->super, 0, sizeof(c->super));
	memset(&c->refresh, 0, sizeof(c->refresh));
	memset(&c->vui_h264, 0, sizeof(c->vui_h264));
	memset(&c->vui_h265, 0, sizeof(c->vui_h265));
	c->ref = (struct veu_ref) { .mode = c->mem_mode, .m = 1, .n = 1 };
	c->max_frames = VEU_FRAMES;
	c->map_now = 0;
	c->bg_data = false;
	c->cur_w = 0;
	c->cur_h = 0;
	memset(c->last_len, 0, sizeof(c->last_len));
	c->last_qp = 0;
	c->last_format = 0;
	memset(&c->count, 0, sizeof(c->count));
	memset(&c->in, 0, sizeof(c->in));
	memset(&c->out, 0, sizeof(c->out));
	c->size_pos = 0;
	c->size_cnt = 0;
	c->size_sum = 0;
	reset_coding(c);

	spin_lock_bh(&c->lock);
	c->pic_head = 0;
	c->pic_cnt = 0;
	c->user_head = 0;
	c->user_cnt = 0;
	c->strm.off = in_common ? c->static_off : l.stream;
	c->strm.size = round_down(a->buf_size, 1024);
	c->strm.frames = c->buf->frames;
	veu_strm_reset(&c->strm);
	c->started = false;
	c->created = true;
	spin_unlock_bh(&c->lock);
	return 0;
}

static int set_attr(struct veu_chn *c, const struct veu_attr *a)
{
	struct vrc_cfg rc;
	int ret = attr_check(a, &rc);

	if (ret)
		return ret;
	if (a->codec != c->attr.codec || a->max_w > c->attr.max_w || a->max_h > c->attr.max_h)
		return ERR_NOT_INIT;	/* Molchip's says so */
	c->attr.profile = a->profile;
	c->attr.w = a->w;
	c->attr.h = a->h;
	c->attr.rc_mode = a->rc_mode;
	memcpy(c->attr.rc, a->rc, sizeof(c->attr.rc));
	if (rc.mode == c->rc.cfg.mode)
		vrc_change(&c->rc, &rc);
	else
		vrc_init(&c->rc, &rc);
	c->force_intra = true;
	return 0;
}

/* ---- settings ---- */

static int set_roi(struct veu_chn *c, const u32 *v)
{
	struct veu_roi r;
	u32 i, on = 0;

	if (v[1] >= VEU_ROIS)
		return ERR_ILLEGAL_PARAM;
	memcpy(&r, v + 2, sizeof(r));
	if (r.enable) {
		if (r.qp > VEU_QP_MAX || r.qp < (r.abs_qp ? 0 : -VEU_QP_MAX))
			return ERR_ILLEGAL_PARAM;
		if (r.x < 0 || r.y < 0 || r.x > VEU_MAX_W || r.y > VEU_MAX_H ||
		    !r.w || !r.h || r.w > VEU_MAX_W || r.h > VEU_MAX_H ||
		    ALIGN(r.x, 16) + ALIGN(r.w, 16) > ALIGN(c->attr.w, 16) ||
		    ALIGN(r.y, 16) + ALIGN(r.h, 16) > ALIGN(c->attr.h, 16))
			return ERR_ILLEGAL_PARAM;
		for (i = 0; i < VEU_ROIS; i++)
			on += i != v[1] && c->roi[i].enable;
		if (on == VEU_ROIS - 1) {
			veu_err("channel %u: the hardware has %u regions\n", c->id, on);
			return ERR_NOT_SUPPORT;
		}
	}
	r.enable = !!r.enable;
	r.abs_qp = !!r.abs_qp;
	c->roi[v[1]] = r;
	c->ctu_key = 0;
	return 0;
}

static int set_dblk(struct veu_chn *c, const u32 *v)
{
	struct veu_dblk d;

	memcpy(&d, v + 1, sizeof(d));
	if (d.disable > 1 || d.alpha < -6 || d.alpha > 6 || d.beta < -6 || d.beta > 6)
		return ERR_ILLEGAL_PARAM;
	/*
	 * Molchip's driver takes this for H.265, too, and does nothing with it.
	 * How to tell the hardware is not known, and the stream must not say
	 * anything else than what the hardware does.
	 */
	if (c->attr.codec == VEU_CODEC_H265 && (d.disable || d.alpha || d.beta))
		veu_err("channel %u: deblocking stays as it is for H.265\n", c->id);
	c->dblk = d;
	c->force_intra = true;
	return 0;
}

static int set_ref(struct veu_chn *c, const u32 *v)
{
	struct veu_ref r;

	memcpy(&r, v + 1, sizeof(r));
	if (r.mode > 2 || !r.m || r.m > 50 || !r.n || r.n > 50)
		return ERR_ILLEGAL_PARAM;
	/* The second level needs a buffer of its own, from CreateChn */
	if (r.mode == 2 && c->mem_mode != 2)
		return ERR_ILLEGAL_PARAM;
	if (!smart_ok(c->mem_smart, r.mode))
		return ERR_NOT_SUPPORT;
	/* An H.264 decoder keeps 16 pictures at most */
	if (r.mode == 2 && c->attr.codec == VEU_CODEC_H264 && 1 + (r.n - 1) / r.m > 16)
		return ERR_NOT_SUPPORT;
	c->ref = r;
	c->force_intra = true;
	return 0;
}

static int set_refresh(struct veu_chn *c, const u32 *v)
{
	u32 rows = DIV_ROUND_UP(c->attr.h, c->attr.codec == VEU_CODEC_H264 ? 16 : 64);
	struct veu_refresh r;

	memcpy(&r, v + 1, sizeof(r));
	if (r.enable > 1 || r.i_slice > 1 || !r.lines || r.lines > rows ||
	    !r.step || r.step > (rows + r.lines) / r.lines || r.i_qp > VEU_QP_MAX)
		return ERR_ILLEGAL_PARAM;
	c->refresh = r;
	c->ctu_key = 0;
	c->force_intra = true;
	return 0;
}

static int add_user_data(struct veu_chn *c, const struct veu_user_data *d)
{
	u8 *copy;
	int ret = 0;
	u32 i;

	if (!d->ptr)
		return ERR_NULL_PTR;
	if (!d->len || d->len > VEU_USER_DATA_LEN)
		return ERR_ILLEGAL_PARAM;
	copy = memdup_user((void __user *)(uintptr_t)d->ptr, d->len);
	if (IS_ERR(copy))
		return PTR_ERR(copy);
	spin_lock_bh(&c->lock);
	if (c->user_cnt == VEU_USER_DATA) {
		ret = ERR_FULL;
	} else {
		i = (c->user_head + c->user_cnt) % VEU_USER_DATA;
		memcpy(c->buf->user_data[i].data, copy, d->len);
		c->buf->user_data[i].len = d->len;
		c->user_cnt++;
	}
	spin_unlock_bh(&c->lock);
	kfree(copy);
	return ret;
}

/* ---- pictures in ---- */

/* With a reference to its block, if it has one; may be in a tasklet */
static int queue_pic(struct veu_chn *c, const struct veu_pic *p)
{
	int ret = 0;

	spin_lock_bh(&c->lock);
	if (!c->created) {
		ret = ERR_UNEXIST;
	} else if (!c->started) {
		ret = ERR_NOT_STARTED;
	} else if (c->pic_cnt == VEU_PICS) {
		c->count.lost++;
		c->count.yuv_full++;
		ret = ERR_FULL;
	} else {
		c->buf->pics[(c->pic_head + c->pic_cnt) % VEU_PICS] = *p;
		c->pic_cnt++;
		if (p->pool != VB_INVALID) {
			c->count.bound++;
			c->in.t[c->in.pos] = SYS_GetTimeStamp();
			c->in.pos = (c->in.pos + 1) % ARRAY_SIZE(c->in.t);
			c->in.cnt = min(c->in.cnt + 1, (u32)ARRAY_SIZE(c->in.t));
		}
	}
	spin_unlock_bh(&c->lock);
	if (!ret)
		veu_enc_wake();
	return ret;
}

/*
 * The hardware reads rows of the width rounded up to 16. It also reads the last
 * lines of a height that is no multiple of 16; whether they are there or
 * something else is does not matter, they are cut off.
 */
static int send(struct veu_chn *c, const struct veu_user_pic *u)
{
	struct veu_pic p = {
		.w = u->w, .h = u->h, .luma = u->luma, .chroma = u->chroma,
		.pts = u->pts, .pool = VB_INVALID,
	};
	u32 size;

	if (!READ_ONCE(c->created))
		return ERR_UNEXIST;
	if (!READ_ONCE(c->started))
		return ERR_NOT_STARTED;
	if (!size_ok(p.w, p.h, READ_ONCE(c->mem_w), READ_ONCE(c->mem_h)) ||
	    p.luma % 1024 || p.chroma % 1024)
		return ERR_ILLEGAL_PARAM;
	size = ALIGN(p.w, 16) * p.h;
	if (media_room(p.luma) < size || media_room(p.chroma) < size / 2) {
		veu_err("channel %u: no picture at 0x%08x, 0x%08x\n", c->id, p.luma, p.chroma);
		return ERR_ILLEGAL_PARAM;
	}
	return queue_pic(c, &p);
}

/* The hardware's number for what the picture is packed in, or -1 */
static int input_format(const struct video_frame_info *f)
{
	if (f->pixel_format != PIXEL_FORMAT_YUV_SEMIPLANAR_420 &&
	    f->pixel_format != PIXEL_FORMAT_YUV_420_BLOCK)
		return -1;
	switch (f->compress_mode) {
	case COMPRESS_MODE_NONE:
		return 0;
	case COMPRESS_MODE_TILE_192:
		return 1;
	case COMPRESS_MODE_TILE_224:
		return 5;
	case COMPRESS_MODE_TILE_256:
		return 9;
	default:
		return -1;
	}
}

/* Is all that the hardware reads of it in its block? */
static bool in_block(const struct video_frame_info *f)
{
	u32 blk = VB_Phy2Handle(f->phys[0]), start, end, size;

	if (blk == VB_INVALID || !VB_IsBlkValid(f->pool, f->phys[0]))
		return false;
	start = VB_Handle2Phys(blk);
	end = start + VB_Handle2BlkSize(blk);
	if (f->phys[1] < start || f->phys[1] >= end)
		return false;
	/* The size of a compressed one is not known here */
	if (f->compress_mode != COMPRESS_MODE_NONE)
		return true;
	size = ALIGN(f->width, 16) * f->height;
	return f->stride[0] == ALIGN(f->width, 16) &&
	       end - f->phys[0] >= size && end - f->phys[1] >= size / 2;
}

int veu_receive(u32 dev, u32 chn, u32 block, u32 type, void *data)
{
	const struct video_frame_info *f = data;
	struct veu_chn *c;
	struct veu_pic p;
	int format, ret;

	if (chn >= veu_max_chn)
		return ERR_INVALID_CHN;
	c = &veu_chns[chn];
	if (!READ_ONCE(c->started))
		return ERR_NOT_STARTED;
	/* Molchip's takes nothing from vdu and vgs, whose type is VDEC_FRAME */
	if (type != MPP_DATA_VPSS_FRAME && type != MPP_DATA_VDEC_FRAME)
		return ERR_MPP_NOT_SUPPORT;
	format = input_format(f);
	if (format < 0)
		return ERR_MPP_NOT_SUPPORT;
	if (!size_ok(f->width, f->height, VEU_MAX_W, VEU_MAX_H) ||
	    f->phys[0] % 1024 || f->phys[1] % 1024 || !in_block(f)) {
		veu_err("channel %u: cannot take %ux%u, stride %u at 0x%08x, 0x%08x\n", chn,
			f->width, f->height, f->stride[0], f->phys[0], f->phys[1]);
		return ERR_ILLEGAL_PARAM;
	}

	p = (struct veu_pic) {
		.w = f->width, .h = f->height, .luma = f->phys[0], .chroma = f->phys[1],
		.pool = f->pool, .format = format, .pts = f->pts,
	};
	ret = VB_UserAdd(p.pool, p.luma, VB_UID_VENC);
	if (ret)
		return ret;
	ret = queue_pic(c, &p);
	if (ret)
		veu_pic_put(&p);
	return ret;
}

/* ---- streams out ---- */

static long get_stream(struct veu_chn *c, struct venc_stream __user *arg)
{
	struct venc_stream s;
	struct venc_pack __user *up;
	struct venc_pack p;
	struct veu_frame f;
	const struct veu_frame *oldest;
	bool h265;
	u32 phys, user, packs, i;

	if (copy_from_user(&s, arg, sizeof(s)))
		return -EFAULT;

	spin_lock_bh(&c->lock);
	if (!c->created) {
		spin_unlock_bh(&c->lock);
		return ERR_UNEXIST;
	}
	oldest = veu_strm_oldest(&c->strm);
	if (oldest) {
		f = *oldest;
		phys = c->strm_mem->phys + c->strm.off;
		user = c->strm_mem->user + c->strm.off;
		h265 = c->attr.codec == VEU_CODEC_H265;
	}
	spin_unlock_bh(&c->lock);
	if (!oldest)
		return ERR_STRM_EMPTY;

	/* Molchip's does not look at the size of the array: 0 may come from there */
	if (s.pack_cnt && s.pack_cnt < f.packs) {
		veu_err("channel %u: %u packs, there is room for %u\n", c->id, f.packs, s.pack_cnt);
		return ERR_ILLEGAL_PARAM;
	}
	packs = s.packs;
	up = (void __user *)(uintptr_t)packs;
	if (!up)
		return ERR_NULL_PTR;
	for (i = 0; i < f.packs; i++) {
		p = (struct venc_pack) {
			.phys = phys + f.pack[i].off,
			.user = user + f.pack[i].off,
			.len = f.pack[i].len,
			.pts = f.pts,
			.frame_end = i == f.packs - 1,
			.type = f.pack[i].type,
			.zeros = f.pack[i].zeros,
		};
		/* The rest is left as it is */
		if (copy_to_user(&up[i], &p, offsetof(struct venc_pack, data_num)))
			return -EFAULT;
	}

	memset(&s, 0, sizeof(s));
	s.packs = packs;
	s.pack_cnt = f.packs;
	s.seq = f.packs - 1;
	s.bytes = f.len;
	for (i = 0; i < VEU_BLOCK_KINDS; i++)
		s.blocks[i] = f.stats.blocks[i];
	/* Words 12 and 14, or 14 and 16 of the structure */
	if (h265) {
		s.blocks[8] = f.ref_type;
		s.blocks[10] = f.qp;
	} else {
		s.blocks[10] = f.ref_type;
		s.blocks[12] = f.qp;
	}
	s.residual_bits = f.stats.residual_bits;
	s.head_bits = f.stats.head_bits;
	s.madi = f.stats.madi;
	s.madp = f.stats.madp;
	s.distortion[0] = lower_32_bits(f.stats.distortion);
	s.distortion[1] = upper_32_bits(f.stats.distortion);
	s.ctus = f.ctus;
	return copy_to_user(arg, &s, sizeof(s)) ? -EFAULT : 0;
}

static int release_stream(struct veu_chn *c)
{
	bool ok;

	spin_lock_bh(&c->lock);
	ok = c->created && veu_strm_release(&c->strm);
	spin_unlock_bh(&c->lock);
	return ok ? 0 : ERR_STRM_NONE;
}

/* Without the mutex, so that it does not wait for a picture */
static int query(struct veu_chn *c, struct veu_status *s)
{
	bool created;

	spin_lock_bh(&c->lock);
	created = c->created;
	*s = (struct veu_status) {
		.waiting = c->pic_cnt,
		.in_gop = c->n,
		.lost = c->count.lost,
		.unknown3 = -1,
		.ready = c->strm.cnt,
		.unknown5 = -1,
		.unknown6 = -1,
		.last_qp = c->last_qp,
		.unknown8 = -1,
		.rate = c->rc.cfg.mode == VRC_FIXQP ? 0 : c->rc.cfg.rate,
	};
	spin_unlock_bh(&c->lock);
	return created ? 0 : ERR_NOT_CONFIG;
}

/* ---- the calls ---- */

/* Settings of a channel, with its mutex held */
static int settings(struct veu_chn *c, unsigned int cmd, u32 *v)
{
	u32 i;

	if (!c->created)
		return ERR_UNEXIST;

	switch (cmd) {
	case VEU_IOC_SET_ATTR:
		return set_attr(c, (struct veu_attr *)v);
	case VEU_IOC_GET_ATTR:
		*(struct veu_attr *)v = c->attr;
		v[0] = c->id;
		return 0;
	case VEU_IOC_USER_DATA:
		return add_user_data(c, (struct veu_user_data *)v);
	case VEU_IOC_SET_MAX:
		if (!v[0] || v[0] > VEU_FRAMES)
			return ERR_ILLEGAL_PARAM;
		c->max_frames = v[0];
		return 0;
	case VEU_IOC_GET_MAX:
		v[0] = c->max_frames;
		return 0;
	case VEU_IOC_REQUEST_IDR:
		c->force_intra = true;
		return 0;
	case VEU_IOC_SET_ROI:
		return set_roi(c, v);
	case VEU_IOC_GET_ROI:
		i = v[1];
		if (i >= VEU_ROIS)
			return ERR_ILLEGAL_PARAM;
		v[0] = c->id;
		memcpy(v + 2, &c->roi[i], sizeof(c->roi[i]));
		return 0;
	case VEU_IOC_SET_DBLK:
	case VEU_IOC_SET_DBLK2:
		return set_dblk(c, v);
	case VEU_IOC_GET_DBLK:
	case VEU_IOC_GET_DBLK2:
		v[0] = c->id;
		memcpy(v + 1, &c->dblk, sizeof(c->dblk));
		return 0;
	case VEU_IOC_SET_H264_VUI:
		memcpy(&c->vui_h264, v + 1, sizeof(c->vui_h264));
		c->force_intra = true;
		return 0;
	case VEU_IOC_GET_H264_VUI:
		v[0] = c->id;
		memcpy(v + 1, &c->vui_h264, sizeof(c->vui_h264));
		return 0;
	case VEU_IOC_SET_H265_VUI:
		memcpy(&c->vui_h265, v + 1, sizeof(c->vui_h265));
		c->force_intra = true;
		return 0;
	case VEU_IOC_GET_H265_VUI:
		v[0] = c->id;
		memcpy(v + 1, &c->vui_h265, sizeof(c->vui_h265));
		return 0;
	case VEU_IOC_SET_FPS:
		if (!v[1] || !v[2])
			return ERR_ILLEGAL_PARAM;
		vrc_set_fps(&c->rc, fps_of(v[1]), fps_of(v[2]));
		return 0;
	case VEU_IOC_GET_FPS:
		v[0] = c->id;
		v[1] = c->rc.cfg.src_fps;
		v[2] = c->rc.cfg.dst_fps;
		return 0;
	case VEU_IOC_SET_REF:
		return set_ref(c, v);
	case VEU_IOC_GET_REF:
		v[0] = c->id;
		memcpy(v + 1, &c->ref, sizeof(c->ref));
		return 0;
	case VEU_IOC_SET_SUPER:
		if (v[1] > 1 || v[5] < 1 || v[5] > 2)
			return ERR_ILLEGAL_PARAM;
		memcpy(&c->super, v + 1, sizeof(c->super));
		return 0;
	case VEU_IOC_GET_SUPER:
		v[0] = c->id;
		memcpy(v + 1, &c->super, sizeof(c->super));
		return 0;
	case VEU_IOC_SET_PRIO:
		if (v[0] > 1)
			return ERR_ILLEGAL_PARAM;
		WRITE_ONCE(c->priority, v[0]);
		return 0;
	case VEU_IOC_GET_PRIO:
		v[0] = c->priority;
		return 0;
	case VEU_IOC_SET_REFRESH:
		return set_refresh(c, v);
	case VEU_IOC_GET_REFRESH:
		v[0] = c->id;
		memcpy(v + 1, &c->refresh, sizeof(c->refresh));
		return 0;
	case VEU_IOC_ADV_SMART:
		if (v[0] > 1 || (v[0] && !c->mem_smart))
			return ERR_ILLEGAL_PARAM;
		c->smart = v[0];
		reset_coding(c);
		return 0;
	default:
		return ERR_NOT_SUPPORT;
	}
}

static int run_state(struct veu_chn *c, unsigned int cmd)
{
	int ret = 0;

	if (cmd == VEU_IOC_DESTROY)
		mutex_lock(&veu_mutex);
	mutex_lock(&c->mutex);
	switch (cmd) {
	case VEU_IOC_DESTROY:
		destroy(c);
		break;
	case VEU_IOC_RESET:
		if (!c->created)
			break;
		stop(c);
		drop_pics(c);
		spin_lock_bh(&c->lock);
		c->user_cnt = 0;
		veu_strm_reset(&c->strm);
		spin_unlock_bh(&c->lock);
		reset_coding(c);
		break;
	case VEU_IOC_START:
	case VEU_IOC_STOP:
		if (!c->created) {
			ret = ERR_UNEXIST;
		} else if (cmd == VEU_IOC_STOP) {
			/* No picture is being coded: that has the mutex */
			stop(c);
		} else {
			spin_lock_bh(&c->lock);
			c->started = true;
			spin_unlock_bh(&c->lock);
			veu_enc_wake();
		}
		break;
	}
	mutex_unlock(&c->mutex);
	if (cmd == VEU_IOC_DESTROY)
		mutex_unlock(&veu_mutex);
	return ret;
}

static int do_create(struct veu_chn *c, struct veu_attr *a)
{
	int ret;

	a->chn = c->id;
	mutex_lock(&veu_mutex);
	mutex_lock(&c->mutex);
	ret = create(c, a);
	/* libmpi frees the memory then, and does not say so */
	if (ret && ret != ERR_EXIST) {
		veu_mem_put(c->mem);
		c->mem = NULL;
	}
	mutex_unlock(&c->mutex);
	mutex_unlock(&veu_mutex);
	return ret;
}

/* Calls whose argument is one word get -EFAULT for no address, others an error */
static bool one_word(unsigned int cmd)
{
	return _IOC_SIZE(cmd) == sizeof(u32);
}

long veu_chn_ioctl(struct file *file, u32 chn, unsigned int cmd, unsigned long arg)
{
	struct veu_chn *c = &veu_chns[chn];
	void __user *up = (void __user *)arg;
	u64 buf[VEU_ARG_MAX / 8] = {};
	u32 *v = (u32 *)buf;
	int ret;

	switch (cmd) {
	case VEU_IOC_RESET:
		return run_state(c, cmd);
	case VEU_IOC_START_EX:
	case VEU_IOC_SEND_EX:
	case VEU_IOC_SET_ROI_EX:
	case VEU_IOC_GET_ROI_EX:
	case VEU_IOC_27:
		return ERR_MPP_NOT_SUPPORT;
	case VEU_IOC_CREATE:
	case VEU_IOC_DESTROY:
	case VEU_IOC_START:
	case VEU_IOC_STOP:
	case VEU_IOC_QUERY:
	case VEU_IOC_SET_ATTR:
	case VEU_IOC_GET_ATTR:
	case VEU_IOC_GET_STREAM:
	case VEU_IOC_RELEASE:
	case VEU_IOC_USER_DATA:
	case VEU_IOC_SEND:
	case VEU_IOC_SET_MAX:
	case VEU_IOC_GET_MAX:
	case VEU_IOC_REQUEST_IDR:
	case VEU_IOC_SET_ROI:
	case VEU_IOC_GET_ROI:
	case VEU_IOC_SET_DBLK:
	case VEU_IOC_GET_DBLK:
	case VEU_IOC_SET_DBLK2:
	case VEU_IOC_GET_DBLK2:
	case VEU_IOC_SET_H264_VUI:
	case VEU_IOC_GET_H264_VUI:
	case VEU_IOC_SET_H265_VUI:
	case VEU_IOC_GET_H265_VUI:
	case VEU_IOC_SET_FPS:
	case VEU_IOC_GET_FPS:
	case VEU_IOC_SET_REF:
	case VEU_IOC_GET_REF:
	case VEU_IOC_SET_SUPER:
	case VEU_IOC_GET_SUPER:
	case VEU_IOC_SET_PRIO:
	case VEU_IOC_GET_PRIO:
	case VEU_IOC_SET_REFRESH:
	case VEU_IOC_GET_REFRESH:
	case VEU_IOC_ADV_SMART:
		break;
	default:
		return ERR_NOT_SUPPORT;
	}
	if (!arg)
		return one_word(cmd) ? -EFAULT : ERR_NULL_PTR;
	if (cmd == VEU_IOC_GET_STREAM)
		return get_stream(c, up);

	if ((_IOC_DIR(cmd) & _IOC_WRITE) && copy_from_user(buf, up, _IOC_SIZE(cmd)))
		return -EFAULT;
	switch (cmd) {
	case VEU_IOC_CREATE:
		return do_create(c, (struct veu_attr *)buf);
	case VEU_IOC_DESTROY:
	case VEU_IOC_START:
	case VEU_IOC_STOP:
		return run_state(c, cmd);
	case VEU_IOC_SEND:
		return send(c, (struct veu_user_pic *)buf);
	case VEU_IOC_RELEASE:
		return release_stream(c);
	}

	if (cmd == VEU_IOC_QUERY) {
		ret = query(c, (struct veu_status *)buf);
	} else {
		mutex_lock(&c->mutex);
		ret = settings(c, cmd, v);
		mutex_unlock(&c->mutex);
	}
	if (!ret && (_IOC_DIR(cmd) & _IOC_READ) && copy_to_user(up, buf, _IOC_SIZE(cmd)))
		return -EFAULT;
	return ret;
}
