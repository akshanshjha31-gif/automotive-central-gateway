/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Transport-independent diagnostic request handling and stream subscription.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/logging/log.h>

#include <gw/gw_can.h>
#include <gw/gw_diag.h>
#include <gw/gw_diag_proto.h>
#include <gw/gw_fault.h>
#include <gw/gw_health.h>
#include <gw/gw_router.h>
#include <gw/gw_stats.h>
#include <gw/gw_version.h>

LOG_MODULE_REGISTER(gw_diag, CONFIG_GW_LOG_LEVEL);

/* ---------------- Stream subscription ---------------- */

K_MSGQ_DEFINE(gw_stream_queue, sizeof(struct gw_frame), CONFIG_GW_STREAM_QUEUE_LEN, 4);
static K_MUTEX_DEFINE(sub_lock); /* protects sub_peer / sub_expiry_ms */
static struct gw_diag_peer sub_peer;
static uint32_t sub_expiry_ms;
static atomic_t sub_active; /* lock-free fast path for the router */

static bool peer_equal(const struct gw_diag_peer *a, const struct gw_diag_peer *b)
{
	return a->family == b->family && a->port == b->port &&
	       memcmp(a->addr, b->addr, sizeof(a->addr)) == 0;
}

bool gw_diag_stream_active(void)
{
	return atomic_get(&sub_active) != 0;
}

bool gw_diag_stream_peer(struct gw_diag_peer *out)
{
	bool ok;

	k_mutex_lock(&sub_lock, K_FOREVER);
	ok = atomic_get(&sub_active) != 0;
	if (ok) {
		*out = sub_peer;
	}
	k_mutex_unlock(&sub_lock);
	return ok;
}

int gw_diag_stream_enqueue(const struct gw_frame *f)
{
	if (!gw_diag_stream_active()) {
		return -ENOTCONN;
	}
	if (k_msgq_put(&gw_stream_queue, f, K_NO_WAIT) != 0) {
		gw_stats_inc(GW_STAT_ETH_STREAM_DROP);
		gw_fault_report(GW_FAULT_STREAM_QUEUE_OVERFLOW, 0);
		return -ENOBUFS;
	}
	gw_stats_peak(GW_STAT_STREAMQ_PEAK, k_msgq_num_used_get(&gw_stream_queue));
	return 0;
}

int gw_diag_stream_dequeue(struct gw_frame *f, k_timeout_t timeout)
{
	return k_msgq_get(&gw_stream_queue, f, timeout);
}

void gw_diag_stream_reset(void)
{
	k_mutex_lock(&sub_lock, K_FOREVER);
	atomic_clear(&sub_active);
	memset(&sub_peer, 0, sizeof(sub_peer));
	k_msgq_purge(&gw_stream_queue);
	k_mutex_unlock(&sub_lock);
}

void gw_diag_lease_check(uint32_t now_ms)
{
	bool expired = false;

	k_mutex_lock(&sub_lock, K_FOREVER);
	if (atomic_get(&sub_active) != 0 && (int32_t)(now_ms - sub_expiry_ms) >= 0) {
		atomic_clear(&sub_active);
		k_msgq_purge(&gw_stream_queue);
		expired = true;
	}
	k_mutex_unlock(&sub_lock);

	if (expired) {
		gw_fault_report(GW_FAULT_DIAG_LEASE_TIMEOUT, 0);
		LOG_WRN("stream subscription lease expired");
	}
}

static enum gw_diag_err subscribe(const struct gw_diag_peer *peer)
{
	enum gw_diag_err err = GW_DIAG_E_OK;
	uint32_t now = k_uptime_get_32();

	if (peer == NULL || peer->family == 0U) {
		return GW_DIAG_E_NOT_READY;
	}
	k_mutex_lock(&sub_lock, K_FOREVER);
	if (atomic_get(&sub_active) != 0 && !peer_equal(&sub_peer, peer) &&
	    (int32_t)(now - sub_expiry_ms) < 0) {
		err = GW_DIAG_E_BUSY; /* one subscriber at a time */
	} else {
		sub_peer = *peer;
		sub_expiry_ms = now + CONFIG_GW_DIAG_SUB_LEASE_MS;
		atomic_set(&sub_active, 1);
	}
	k_mutex_unlock(&sub_lock);
	return err;
}

static void unsubscribe(const struct gw_diag_peer *peer)
{
	k_mutex_lock(&sub_lock, K_FOREVER);
	if (atomic_get(&sub_active) != 0 && peer != NULL && peer_equal(&sub_peer, peer)) {
		atomic_clear(&sub_active);
		k_msgq_purge(&gw_stream_queue);
	}
	k_mutex_unlock(&sub_lock);
}

/* ---------------- Request handling ---------------- */

struct resp_buf {
	uint8_t *buf;
	size_t cap;
	size_t len; /* payload bytes written so far */
	bool overflow;
};

static uint8_t *rb_reserve(struct resp_buf *rb, size_t n)
{
	uint8_t *p;

	if (rb->overflow || GW_DIAG_HDR_LEN + rb->len + n > rb->cap) {
		rb->overflow = true;
		return NULL;
	}
	p = &rb->buf[GW_DIAG_HDR_LEN + rb->len];
	rb->len += n;
	return p;
}

static void rb_u8(struct resp_buf *rb, uint8_t v)
{
	uint8_t *p = rb_reserve(rb, 1);

	if (p) {
		*p = v;
	}
}

static void rb_u16(struct resp_buf *rb, uint16_t v)
{
	uint8_t *p = rb_reserve(rb, 2);

	if (p) {
		sys_put_be16(v, p);
	}
}

static void rb_u32(struct resp_buf *rb, uint32_t v)
{
	uint8_t *p = rb_reserve(rb, 4);

	if (p) {
		sys_put_be32(v, p);
	}
}

static void build_status(struct resp_buf *rb)
{
	struct gw_fault_record last = gw_fault_last();
	const struct gw_route_table *t = gw_router_table();

	rb_u8(rb, (uint8_t)gw_health_state());
	rb_u8(rb, (uint8_t)gw_can_channel_state(0));
	rb_u8(rb, (uint8_t)gw_can_channel_state(1));
	rb_u8(rb, (uint8_t)gw_health_eth_state());
	rb_u32(rb, gw_fault_active_mask());
	rb_u32(rb, gw_fault_total());
	rb_u16(rb, last.code);
	rb_u16(rb, 0);
	rb_u32(rb, last.detail);
	rb_u32(rb, last.uptime_ms);
	rb_u32(rb, k_uptime_get_32());
	rb_u8(rb, gw_diag_stream_active() ? 1U : 0U);
	rb_u8(rb, t ? (uint8_t)t->count : 0U);
	rb_u16(rb, 0);
}

static enum gw_diag_err handle_frame_request(uint8_t type, const uint8_t *p, size_t n)
{
	struct gw_frame f;
	uint8_t iface;
	enum gw_diag_err err = gw_diag_decode_frame_body(p, n, &iface, &f);
	int ret;

	if (err != GW_DIAG_E_OK) {
		return err;
	}
	if (!gw_router_ready()) {
		return GW_DIAG_E_NOT_READY;
	}

#if defined(CONFIG_GW_DIAG_SIM_INJECT)
	if (type == GW_DIAG_SIM_INJECT_CAN) {
		struct can_frame zf;

		if (!GW_IF_IS_CAN(iface)) {
			return GW_DIAG_E_BAD_PAYLOAD;
		}
		/* Invalid content is deliberately passed through so that the
		 * receive-path validation can be exercised end to end.
		 */
		f.src_if = iface;
		zf = (struct can_frame){0};
		zf.id = f.id;
		zf.dlc = f.len;
		zf.flags = ((f.flags & GW_FRAME_EXT) ? CAN_FRAME_IDE : 0U) |
			   ((f.flags & GW_FRAME_RTR) ? CAN_FRAME_RTR : 0U) |
			   ((f.flags & ~GW_FRAME_FLAGS_VALID) ? CAN_FRAME_FDF : 0U);
		memcpy(zf.data, f.data, f.len);
		gw_can_rx_frame(iface, &zf);
		return GW_DIAG_E_OK;
	}
#else
	ARG_UNUSED(type);
#endif

	ret = gw_router_eth_to_can(&f, iface);
	switch (ret) {
	case 0:
		gw_stats_inc(GW_STAT_ETH_CAN_SEND_OK);
		return GW_DIAG_E_OK;
	case -EACCES:
		gw_stats_inc(GW_STAT_ETH_CAN_SEND_DENIED);
		return GW_DIAG_E_ROUTE_DENIED;
	case -EINVAL:
		gw_stats_inc(GW_STAT_ETH_CAN_SEND_DENIED);
		return GW_DIAG_E_INVALID_FRAME;
	case -ENOBUFS:
		return GW_DIAG_E_QUEUE_FULL;
	default:
		return GW_DIAG_E_NOT_READY;
	}
}

static size_t nack(uint8_t *resp, size_t cap, uint16_t seq, uint8_t type, enum gw_diag_err e)
{
	size_t len = gw_diag_encode_nack(resp, cap, seq, type, e);

	gw_stats_inc(GW_STAT_DIAG_NACK);
	if (len > 0U) {
		gw_stats_inc(GW_STAT_DIAG_TX);
	}
	return len;
}

static void invalid_packet(enum gw_diag_err e)
{
	gw_stats_inc(GW_STAT_DIAG_INVALID);
	gw_fault_report(GW_FAULT_INVALID_DIAG_PACKET, e);
}

size_t gw_diag_handle(const uint8_t *req, size_t n, const struct gw_diag_peer *peer, uint8_t *resp,
		      size_t cap)
{
	struct gw_diag_hdr h = {0};
	const uint8_t *pl = NULL;
	enum gw_diag_err err = gw_diag_parse(req, n, &h, &pl);
	struct resp_buf rb = {.buf = resp, .cap = cap};
	size_t out;

	if (err == GW_DIAG_E_DROP) {
		invalid_packet(err);
		return 0;
	}
	if (err != GW_DIAG_E_OK) {
		invalid_packet(err);
		return nack(resp, cap, h.seq, h.type, err);
	}
	gw_stats_inc(GW_STAT_DIAG_RX);

	/* Requests without a payload must have len == 0 */
	switch (h.type) {
	case GW_DIAG_PING:
	case GW_DIAG_GET_STATUS:
	case GW_DIAG_GET_STATS:
	case GW_DIAG_GET_FAULTS:
	case GW_DIAG_RESET_STATS:
	case GW_DIAG_SUBSCRIBE:
	case GW_DIAG_UNSUBSCRIBE:
		if (h.len != 0U) {
			invalid_packet(GW_DIAG_E_BAD_PAYLOAD);
			return nack(resp, cap, h.seq, h.type, GW_DIAG_E_BAD_PAYLOAD);
		}
		break;
	default:
		break;
	}

	switch (h.type) {
	case GW_DIAG_PING:
		rb_u32(&rb, k_uptime_get_32());
		rb_u8(&rb, GW_FW_VERSION_MAJOR);
		rb_u8(&rb, GW_FW_VERSION_MINOR);
		rb_u8(&rb, GW_FW_VERSION_PATCH);
		rb_u8(&rb, GW_DIAG_VERSION);
		break;
	case GW_DIAG_GET_STATUS:
		build_status(&rb);
		break;
	case GW_DIAG_GET_STATS:
		rb_u8(&rb, GW_STAT_COUNT);
		rb_u8(&rb, 0);
		rb_u16(&rb, 0);
		for (int i = 0; i < GW_STAT_COUNT; i++) {
			rb_u32(&rb, gw_stats_get((enum gw_stat)i));
		}
		break;
	case GW_DIAG_GET_FAULTS:
		rb_u8(&rb, GW_FAULT_COUNT);
		rb_u8(&rb, 0);
		rb_u16(&rb, 0);
		for (int i = 0; i < GW_FAULT_COUNT; i++) {
			rb_u32(&rb, gw_fault_count((enum gw_fault)i));
		}
		break;
	case GW_DIAG_RESET_STATS:
		gw_stats_reset();
		gw_fault_reset_counters();
		break;
	case GW_DIAG_GET_ROUTE_STATS: {
		const struct gw_route_table *t = gw_router_table();
		size_t total = t ? t->count : 0U;
		uint8_t start;
		size_t cnt;

		if (h.len != 1U) {
			invalid_packet(GW_DIAG_E_BAD_PAYLOAD);
			return nack(resp, cap, h.seq, h.type, GW_DIAG_E_BAD_PAYLOAD);
		}
		start = pl[0];
		cnt = (start < total) ? MIN(total - start, 64U) : 0U;
		rb_u8(&rb, (uint8_t)total);
		rb_u8(&rb, start);
		rb_u8(&rb, (uint8_t)cnt);
		rb_u8(&rb, 0);
		for (size_t i = 0; i < cnt; i++) {
			rb_u32(&rb, gw_stats_route_hits((int)(start + i)));
		}
		break;
	}
	case GW_DIAG_SUBSCRIBE:
		err = subscribe(peer);
		if (err != GW_DIAG_E_OK) {
			return nack(resp, cap, h.seq, h.type, err);
		}
		rb_u32(&rb, CONFIG_GW_DIAG_SUB_LEASE_MS);
		break;
	case GW_DIAG_UNSUBSCRIBE:
		unsubscribe(peer);
		break;
	case GW_DIAG_CAN_SEND:
#if defined(CONFIG_GW_DIAG_SIM_INJECT)
	case GW_DIAG_SIM_INJECT_CAN:
#endif
		err = handle_frame_request(h.type, pl, h.len);
		if (err != GW_DIAG_E_OK) {
			if (err == GW_DIAG_E_BAD_PAYLOAD) {
				invalid_packet(err);
			}
			return nack(resp, cap, h.seq, h.type, err);
		}
		break;
	default:
		invalid_packet(GW_DIAG_E_UNKNOWN_TYPE);
		return nack(resp, cap, h.seq, h.type, GW_DIAG_E_UNKNOWN_TYPE);
	}

	if (rb.overflow) {
		gw_fault_report(GW_FAULT_INTERNAL, h.type);
		return 0;
	}
	out = gw_diag_write_hdr(resp, cap, (uint8_t)(h.type | GW_DIAG_RESP_BIT), h.seq,
				(uint16_t)rb.len);
	if (out == 0U) {
		return 0;
	}
	gw_stats_inc(GW_STAT_DIAG_TX);
	return out + rb.len;
}
