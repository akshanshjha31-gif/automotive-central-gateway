/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Diagnostic request handling (transport independent) and the single
 * CAN-to-Ethernet stream subscription.
 *
 * Runs in the gw_diag thread. Nothing in here blocks for longer than a
 * short mutex hold, so one request always produces its reply promptly.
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

/* GET_ROUTE_STATS is paged so a large table never overflows one datagram:
 * 4-byte page header + 64 * u32 = 260 bytes < GW_DIAG_MAX_PAYLOAD.
 */
#define ROUTE_STATS_PER_PAGE 64U
BUILD_ASSERT(4U + ROUTE_STATS_PER_PAGE * 4U <= GW_DIAG_MAX_PAYLOAD);

/* GET_STATUS reports exactly two channel state bytes. */
BUILD_ASSERT(GW_CAN_CHANNEL_COUNT == 2U, "GET_STATUS layout assumes two CAN channels");

/* ---------------- Stream subscription ---------------- */

K_MSGQ_DEFINE(gw_stream_queue, sizeof(struct gw_frame), CONFIG_GW_STREAM_QUEUE_LEN, 4);

/* sub_lock protects sub_peer and sub_expiry_ms. sub_active is also read
 * without the lock by the router (once per forwarded frame), which is why
 * it is an atomic and not a plain bool.
 */
static K_MUTEX_DEFINE(sub_lock);
static struct gw_diag_peer sub_peer;
static uint32_t sub_expiry_ms;
static atomic_t sub_active;

static bool peer_equal(const struct gw_diag_peer *a, const struct gw_diag_peer *b)
{
	return a->family == b->family && a->port == b->port &&
	       memcmp(a->addr, b->addr, sizeof(a->addr)) == 0;
}

/* Wrap-safe "now is at or after deadline" for k_uptime_get_32() values. */
static bool time_reached(uint32_t now_ms, uint32_t deadline_ms)
{
	return (int32_t)(now_ms - deadline_ms) >= 0;
}

/* Caller holds sub_lock. */
static void drop_subscription_locked(void)
{
	atomic_clear(&sub_active);
	k_msgq_purge(&gw_stream_queue);
}

bool gw_diag_stream_active(void)
{
	return atomic_get(&sub_active) != 0;
}

bool gw_diag_stream_peer(struct gw_diag_peer *out)
{
	bool active;

	k_mutex_lock(&sub_lock, K_FOREVER);
	active = gw_diag_stream_active();
	if (active) {
		*out = sub_peer;
	}
	k_mutex_unlock(&sub_lock);
	return active;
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
	drop_subscription_locked();
	memset(&sub_peer, 0, sizeof(sub_peer));
	k_mutex_unlock(&sub_lock);
}

void gw_diag_lease_check(uint32_t now_ms)
{
	bool expired = false;

	k_mutex_lock(&sub_lock, K_FOREVER);
	if (gw_diag_stream_active() && time_reached(now_ms, sub_expiry_ms)) {
		drop_subscription_locked();
		expired = true;
	}
	k_mutex_unlock(&sub_lock);

	/* Report outside the lock: logging can take a while. */
	if (expired) {
		gw_fault_report(GW_FAULT_DIAG_LEASE_TIMEOUT, 0);
		LOG_WRN("stream subscription lease expired");
	}
}

static enum gw_diag_err subscribe(const struct gw_diag_peer *peer)
{
	enum gw_diag_err err = GW_DIAG_E_OK;
	uint32_t now = k_uptime_get_32();
	bool same_peer;

	if (peer == NULL || peer->family == 0U) {
		return GW_DIAG_E_NOT_READY;
	}

	k_mutex_lock(&sub_lock, K_FOREVER);
	same_peer = gw_diag_stream_active() && peer_equal(&sub_peer, peer);

	if (gw_diag_stream_active() && !same_peer && !time_reached(now, sub_expiry_ms)) {
		/* One subscriber at a time; someone else holds a live lease. */
		err = GW_DIAG_E_BUSY;
	} else {
		if (!same_peer) {
			/* New owner: discard anything still queued for the
			 * previous (expired or unsubscribed) client.
			 */
			k_msgq_purge(&gw_stream_queue);
			sub_peer = *peer;
		}
		sub_expiry_ms = now + CONFIG_GW_DIAG_SUB_LEASE_MS;
		atomic_set(&sub_active, 1);
	}
	k_mutex_unlock(&sub_lock);
	return err;
}

static void unsubscribe(const struct gw_diag_peer *peer)
{
	k_mutex_lock(&sub_lock, K_FOREVER);
	/* Only the current subscriber may cancel its own subscription. */
	if (gw_diag_stream_active() && peer != NULL && peer_equal(&sub_peer, peer)) {
		drop_subscription_locked();
	}
	k_mutex_unlock(&sub_lock);
}

/* ---------------- Response builder ---------------- */

/* Appends big-endian fields after the header. On overflow it stops writing
 * and sets `overflow`, so handlers can append without checking every call;
 * gw_diag_handle() checks once at the end.
 */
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

	if (p != NULL) {
		*p = v;
	}
}

static void rb_u16(struct resp_buf *rb, uint16_t v)
{
	uint8_t *p = rb_reserve(rb, 2);

	if (p != NULL) {
		sys_put_be16(v, p);
	}
}

static void rb_u32(struct resp_buf *rb, uint32_t v)
{
	uint8_t *p = rb_reserve(rb, 4);

	if (p != NULL) {
		sys_put_be32(v, p);
	}
}

/* ---------------- Request handlers ---------------- */

/* Each handler gets the validated header and payload, appends its response
 * payload to `rb` and returns GW_DIAG_E_OK, or an error to be NACKed.
 */
struct diag_request {
	const struct gw_diag_hdr *hdr;
	const uint8_t *payload;
	const struct gw_diag_peer *peer;
};

static enum gw_diag_err handle_ping(const struct diag_request *req, struct resp_buf *rb)
{
	ARG_UNUSED(req);

	rb_u32(rb, k_uptime_get_32());
	rb_u8(rb, GW_FW_VERSION_MAJOR);
	rb_u8(rb, GW_FW_VERSION_MINOR);
	rb_u8(rb, GW_FW_VERSION_PATCH);
	rb_u8(rb, GW_DIAG_VERSION);
	return GW_DIAG_E_OK;
}

static enum gw_diag_err handle_get_status(const struct diag_request *req, struct resp_buf *rb)
{
	struct gw_fault_record last = gw_fault_last();
	const struct gw_route_table *t = gw_router_table();

	ARG_UNUSED(req);

	rb_u8(rb, (uint8_t)gw_health_state());
	rb_u8(rb, (uint8_t)gw_can_channel_state(GW_IF_CAN0));
	rb_u8(rb, (uint8_t)gw_can_channel_state(GW_IF_CAN1));
	rb_u8(rb, (uint8_t)gw_health_eth_state());
	rb_u32(rb, gw_fault_active_mask());
	rb_u32(rb, gw_fault_total());
	rb_u16(rb, last.code);
	rb_u16(rb, 0); /* reserved */
	rb_u32(rb, last.detail);
	rb_u32(rb, last.uptime_ms);
	rb_u32(rb, k_uptime_get_32());
	rb_u8(rb, gw_diag_stream_active() ? 1U : 0U);
	rb_u8(rb, (t != NULL) ? (uint8_t)t->count : 0U);
	rb_u16(rb, 0); /* reserved */
	return GW_DIAG_E_OK;
}

/* GET_STATS and GET_FAULTS share one layout: u8 count, 3 reserved bytes,
 * then count * u32.
 */
static void put_counter_block_header(struct resp_buf *rb, uint8_t count)
{
	rb_u8(rb, count);
	rb_u8(rb, 0);
	rb_u16(rb, 0);
}

static enum gw_diag_err handle_get_stats(const struct diag_request *req, struct resp_buf *rb)
{
	ARG_UNUSED(req);

	put_counter_block_header(rb, GW_STAT_COUNT);
	for (int i = 0; i < GW_STAT_COUNT; i++) {
		rb_u32(rb, gw_stats_get((enum gw_stat)i));
	}
	return GW_DIAG_E_OK;
}

static enum gw_diag_err handle_get_faults(const struct diag_request *req, struct resp_buf *rb)
{
	ARG_UNUSED(req);

	put_counter_block_header(rb, GW_FAULT_COUNT);
	for (int i = 0; i < GW_FAULT_COUNT; i++) {
		rb_u32(rb, gw_fault_count((enum gw_fault)i));
	}
	return GW_DIAG_E_OK;
}

static enum gw_diag_err handle_reset_stats(const struct diag_request *req, struct resp_buf *rb)
{
	ARG_UNUSED(req);
	ARG_UNUSED(rb);

	/* Active faults are conditions, not history: they stay set. */
	gw_stats_reset();
	gw_fault_reset_counters();
	return GW_DIAG_E_OK;
}

/* Request: u8 first rule index. Response: u8 total, u8 first, u8 count,
 * u8 reserved, count * u32 hit counters.
 */
static enum gw_diag_err handle_get_route_stats(const struct diag_request *req, struct resp_buf *rb)
{
	const struct gw_route_table *t = gw_router_table();
	size_t total = (t != NULL) ? t->count : 0U;
	uint8_t first;
	size_t count = 0U;

	if (req->hdr->len != 1U) {
		return GW_DIAG_E_BAD_PAYLOAD;
	}
	first = req->payload[0];
	if (first < total) {
		count = MIN(total - first, ROUTE_STATS_PER_PAGE);
	}

	rb_u8(rb, (uint8_t)total);
	rb_u8(rb, first);
	rb_u8(rb, (uint8_t)count);
	rb_u8(rb, 0);
	for (size_t i = 0; i < count; i++) {
		rb_u32(rb, gw_stats_route_hits((int)(first + i)));
	}
	return GW_DIAG_E_OK;
}

static enum gw_diag_err handle_subscribe(const struct diag_request *req, struct resp_buf *rb)
{
	enum gw_diag_err err = subscribe(req->peer);

	if (err == GW_DIAG_E_OK) {
		rb_u32(rb, CONFIG_GW_DIAG_SUB_LEASE_MS);
	}
	return err;
}

static enum gw_diag_err handle_unsubscribe(const struct diag_request *req, struct resp_buf *rb)
{
	ARG_UNUSED(rb);

	unsubscribe(req->peer);
	return GW_DIAG_E_OK;
}

static enum gw_diag_err handle_can_send(const struct diag_request *req, struct resp_buf *rb)
{
	struct gw_frame f;
	uint8_t dst_if;
	enum gw_diag_err err;

	ARG_UNUSED(rb);

	err = gw_diag_decode_frame_body(req->payload, req->hdr->len, &dst_if, &f);
	if (err != GW_DIAG_E_OK) {
		return err;
	}
	if (!gw_router_ready()) {
		return GW_DIAG_E_NOT_READY;
	}

	switch (gw_router_eth_to_can(&f, dst_if)) {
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
	default: /* -ENETDOWN (channel bus-off/down) or -EPERM */
		return GW_DIAG_E_NOT_READY;
	}
}

#if defined(CONFIG_GW_DIAG_SIM_INJECT)
/* native_sim only: feed a frame into the CAN receive path as if it arrived
 * on channel `iface`. Invalid content is deliberately let through, so the
 * e2e tests can exercise the RX-side validation.
 */
static enum gw_diag_err handle_sim_inject(const struct diag_request *req, struct resp_buf *rb)
{
	struct gw_frame f;
	struct can_frame zf;
	uint8_t iface;
	enum gw_diag_err err;

	ARG_UNUSED(rb);

	err = gw_diag_decode_frame_body(req->payload, req->hdr->len, &iface, &f);
	if (err != GW_DIAG_E_OK) {
		return err;
	}
	if (!gw_router_ready()) {
		return GW_DIAG_E_NOT_READY;
	}
	if (!GW_IF_IS_CAN(iface)) {
		return GW_DIAG_E_BAD_PAYLOAD;
	}

	gw_can_to_zephyr(&f, &zf);
	if ((f.flags & ~GW_FRAME_FLAGS_VALID) != 0U) {
		/* Map unknown flag bits to FDF so the RX path rejects it */
		zf.flags |= CAN_FRAME_FDF;
	}
	gw_can_rx_frame(iface, &zf);
	return GW_DIAG_E_OK;
}
#endif

/* ---------------- Dispatch ---------------- */

typedef enum gw_diag_err (*diag_handler_fn)(const struct diag_request *req, struct resp_buf *rb);

struct diag_command {
	uint8_t type;
	bool no_payload; /* request must have len == 0 */
	diag_handler_fn handler;
};

static const struct diag_command commands[] = {
	{GW_DIAG_PING, true, handle_ping},
	{GW_DIAG_GET_STATUS, true, handle_get_status},
	{GW_DIAG_GET_STATS, true, handle_get_stats},
	{GW_DIAG_GET_FAULTS, true, handle_get_faults},
	{GW_DIAG_RESET_STATS, true, handle_reset_stats},
	{GW_DIAG_GET_ROUTE_STATS, false, handle_get_route_stats},
	{GW_DIAG_SUBSCRIBE, true, handle_subscribe},
	{GW_DIAG_UNSUBSCRIBE, true, handle_unsubscribe},
	{GW_DIAG_CAN_SEND, false, handle_can_send},
#if defined(CONFIG_GW_DIAG_SIM_INJECT)
	{GW_DIAG_SIM_INJECT_CAN, false, handle_sim_inject},
#endif
};

static const struct diag_command *find_command(uint8_t type)
{
	for (size_t i = 0; i < ARRAY_SIZE(commands); i++) {
		if (commands[i].type == type) {
			return &commands[i];
		}
	}
	return NULL;
}

/* Errors that mean the tester sent something malformed (as opposed to a
 * well-formed request we refuse, e.g. BUSY or ROUTE_DENIED). Only these
 * count as invalid diagnostic packets.
 */
static bool is_malformed(enum gw_diag_err err)
{
	return err == GW_DIAG_E_BAD_VERSION || err == GW_DIAG_E_BAD_LENGTH ||
	       err == GW_DIAG_E_BAD_PAYLOAD || err == GW_DIAG_E_UNKNOWN_TYPE;
}

static size_t reject(uint8_t *resp, size_t cap, const struct gw_diag_hdr *h, enum gw_diag_err err)
{
	size_t len;

	if (is_malformed(err)) {
		gw_stats_inc(GW_STAT_DIAG_INVALID);
		gw_fault_report(GW_FAULT_INVALID_DIAG_PACKET, err);
	}

	len = gw_diag_encode_nack(resp, cap, h->seq, h->type, err);
	gw_stats_inc(GW_STAT_DIAG_NACK);
	if (len > 0U) {
		gw_stats_inc(GW_STAT_DIAG_TX);
	}
	return len;
}

size_t gw_diag_handle(const uint8_t *req, size_t n, const struct gw_diag_peer *peer, uint8_t *resp,
		      size_t cap)
{
	struct gw_diag_hdr h = {0};
	const uint8_t *payload = NULL;
	struct resp_buf rb = {.buf = resp, .cap = cap};
	const struct diag_command *cmd;
	struct diag_request request;
	enum gw_diag_err err;
	size_t hdr_len;

	err = gw_diag_parse(req, n, &h, &payload);
	if (err == GW_DIAG_E_DROP) {
		/* Not our protocol (short or wrong magic): count it, stay silent. */
		gw_stats_inc(GW_STAT_DIAG_INVALID);
		gw_fault_report(GW_FAULT_INVALID_DIAG_PACKET, err);
		return 0;
	}
	if (err != GW_DIAG_E_OK) {
		return reject(resp, cap, &h, err);
	}
	gw_stats_inc(GW_STAT_DIAG_RX);

	cmd = find_command(h.type);
	if (cmd == NULL) {
		return reject(resp, cap, &h, GW_DIAG_E_UNKNOWN_TYPE);
	}
	if (cmd->no_payload && h.len != 0U) {
		return reject(resp, cap, &h, GW_DIAG_E_BAD_PAYLOAD);
	}

	request = (struct diag_request){.hdr = &h, .payload = payload, .peer = peer};
	err = cmd->handler(&request, &rb);
	if (err != GW_DIAG_E_OK) {
		return reject(resp, cap, &h, err);
	}

	if (rb.overflow) {
		/* Response layouts are fixed; this means `cap` is too small. */
		gw_fault_report(GW_FAULT_INTERNAL, h.type);
		return 0;
	}
	hdr_len = gw_diag_write_hdr(resp, cap, (uint8_t)(h.type | GW_DIAG_RESP_BIT), h.seq,
				    (uint16_t)rb.len);
	if (hdr_len == 0U) {
		return 0;
	}
	gw_stats_inc(GW_STAT_DIAG_TX);
	return hdr_len + rb.len;
}
