/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/can.h>
#include <zephyr/logging/log.h>

#include <gw/gw_can.h>
#include <gw/gw_fault.h>
#include <gw/gw_frame.h>
#include <gw/gw_router.h>
#include <gw/gw_stats.h>

LOG_MODULE_REGISTER(gw_can, CONFIG_GW_LOG_LEVEL);

BUILD_ASSERT(DT_NODE_EXISTS(DT_ALIAS(gw_can0)), "devicetree alias gw-can0 is required");
BUILD_ASSERT(DT_NODE_EXISTS(DT_ALIAS(gw_can1)), "devicetree alias gw-can1 is required");
BUILD_ASSERT(GW_CAN_CHANNEL_COUNT == 2U, "update the channel table below");

struct gw_can_channel {
	const struct device *dev;
	atomic_t state; /* enum gw_can_ch_state */
	struct k_msgq *txq;
	struct k_thread thread;
};

K_MSGQ_DEFINE(gw_can_txq0, sizeof(struct gw_frame), CONFIG_GW_CAN_TX_QUEUE_LEN, 4);
K_MSGQ_DEFINE(gw_can_txq1, sizeof(struct gw_frame), CONFIG_GW_CAN_TX_QUEUE_LEN, 4);
K_THREAD_STACK_ARRAY_DEFINE(gw_can_tx_stacks, GW_CAN_CHANNEL_COUNT, CONFIG_GW_CAN_TX_STACK_SIZE);

static struct gw_can_channel channels[GW_CAN_CHANNEL_COUNT] = {
	{.dev = DEVICE_DT_GET(DT_ALIAS(gw_can0)), .txq = &gw_can_txq0},
	{.dev = DEVICE_DT_GET(DT_ALIAS(gw_can1)), .txq = &gw_can_txq1},
};

/* Peak gauges sit after the per-channel blocks in enum gw_stat, so they
 * cannot use GW_STAT_CH(); map them explicitly.
 */
static const enum gw_stat txq_peak_stat[GW_CAN_CHANNEL_COUNT] = {
	GW_STAT_CAN0_TXQ_PEAK,
	GW_STAT_CAN1_TXQ_PEAK,
};

static const char *const tx_thread_names[GW_CAN_CHANNEL_COUNT] = {
	"gw_can_tx0",
	"gw_can_tx1",
};

static bool channel_operational(enum gw_can_ch_state st)
{
	return st == GW_CH_ERROR_ACTIVE || st == GW_CH_ERROR_WARNING || st == GW_CH_ERROR_PASSIVE;
}

static enum gw_can_ch_state map_state(enum can_state st)
{
	switch (st) {
	case CAN_STATE_ERROR_ACTIVE:
		return GW_CH_ERROR_ACTIVE;
	case CAN_STATE_ERROR_WARNING:
		return GW_CH_ERROR_WARNING;
	case CAN_STATE_ERROR_PASSIVE:
		return GW_CH_ERROR_PASSIVE;
	case CAN_STATE_BUS_OFF:
		return GW_CH_BUS_OFF;
	case CAN_STATE_STOPPED:
		return GW_CH_STOPPED;
	}
	return GW_CH_DOWN;
}

enum gw_status gw_can_from_zephyr(const struct can_frame *in, unsigned int ch, struct gw_frame *out)
{
	uint8_t len;

	if ((in->flags & (CAN_FRAME_FDF | CAN_FRAME_BRS)) != 0U) {
		return GW_ERR_FRAME_FD_UNSUPPORTED;
	}
	if (in->dlc > CAN_MAX_DLC) {
		return GW_ERR_FRAME_LEN;
	}
	len = in->dlc;

	memset(out, 0, sizeof(*out));
	out->id = in->id;
	out->len = len;
	out->src_if = (uint8_t)ch;
	out->flags = ((in->flags & CAN_FRAME_IDE) ? GW_FRAME_EXT : 0U) |
		     ((in->flags & CAN_FRAME_RTR) ? GW_FRAME_RTR : 0U);
	if ((out->flags & GW_FRAME_RTR) == 0U) {
		memcpy(out->data, in->data, len);
	}
	return gw_frame_validate(out);
}

void gw_can_to_zephyr(const struct gw_frame *in, struct can_frame *out)
{
	memset(out, 0, sizeof(*out));
	out->id = in->id;
	out->dlc = in->len; /* classic CAN: DLC == length for 0..8 */
	out->flags = ((in->flags & GW_FRAME_EXT) ? CAN_FRAME_IDE : 0U) |
		     ((in->flags & GW_FRAME_RTR) ? CAN_FRAME_RTR : 0U);
	if ((in->flags & GW_FRAME_RTR) == 0U) {
		memcpy(out->data, in->data, in->len);
	}
}

void gw_can_rx_frame(unsigned int ch, const struct can_frame *frame)
{
	struct gw_frame f;
	enum gw_status st;

	if (ch >= GW_CAN_CHANNEL_COUNT) {
		return;
	}
	gw_stats_inc(GW_STAT_CH(GW_STAT_CAN0_RX, ch));

	st = gw_can_from_zephyr(frame, ch, &f);
	if (st != GW_OK) {
		gw_stats_inc(GW_STAT_FRAME_INVALID);
		gw_fault_report(GW_FAULT_INVALID_FRAME, GW_FAULT_DETAIL(ch, st));
		return;
	}
	(void)gw_router_submit(&f); /* drop on full queue is counted there */
}

/* Driver context (typically ISR): must not block. */
static void rx_callback(const struct device *dev, struct can_frame *frame, void *user_data)
{
	ARG_UNUSED(dev);
	gw_can_rx_frame((unsigned int)(uintptr_t)user_data, frame);
}

/* Driver context (typically ISR): must not block. */
static void state_callback(const struct device *dev, enum can_state state,
			   struct can_bus_err_cnt err_cnt, void *user_data)
{
	unsigned int ch = (unsigned int)(uintptr_t)user_data;
	enum gw_can_ch_state gs = map_state(state);

	ARG_UNUSED(dev);
	ARG_UNUSED(err_cnt);
	atomic_set(&channels[ch].state, gs);

	/* Condition faults are cleared by the health monitor once no channel
	 * is in that state any more.
	 */
	if (gs == GW_CH_BUS_OFF) {
		(void)gw_fault_set_active(GW_FAULT_CAN_BUS_OFF, ch);
	} else if (gs == GW_CH_ERROR_PASSIVE) {
		(void)gw_fault_set_active(GW_FAULT_CAN_ERROR_PASSIVE, ch);
	}
}

/* @p err is a negative errno from can_send() or the TX-done callback. */
static void report_tx_error(unsigned int ch, int err)
{
	gw_stats_inc(GW_STAT_CH(GW_STAT_CAN0_TX_ERR, ch));
	gw_fault_report(GW_FAULT_CAN_TX_ERROR, GW_FAULT_DETAIL(ch, -err));
}

/* Driver context (typically ISR): must not block. */
static void tx_done_callback(const struct device *dev, int error, void *user_data)
{
	unsigned int ch = (unsigned int)(uintptr_t)user_data;

	ARG_UNUSED(dev);
	if (error == 0) {
		gw_stats_inc(GW_STAT_CH(GW_STAT_CAN0_TX_OK, ch));
	} else {
		report_tx_error(ch, error);
	}
}

static void tx_thread(void *p1, void *p2, void *p3)
{
	const unsigned int ch = (unsigned int)(uintptr_t)p1;
	struct gw_can_channel *c = &channels[ch];
	struct gw_frame f;
	struct can_frame zf;
	int ret;

	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	for (;;) {
		(void)k_msgq_get(c->txq, &f, K_FOREVER);

		/* The channel may have gone bus-off while this frame sat in
		 * the queue. Don't hand it to a controller that can't send it.
		 */
		if (!channel_operational((enum gw_can_ch_state)atomic_get(&c->state))) {
			gw_stats_inc(GW_STAT_CH(GW_STAT_CAN0_TXQ_DROP, ch));
			continue;
		}

		gw_can_to_zephyr(&f, &zf);
		ret = can_send(c->dev, &zf, K_MSEC(CONFIG_GW_CAN_TX_TIMEOUT_MS), tx_done_callback,
			       (void *)(uintptr_t)ch);
		if (ret == -EAGAIN) {
			gw_stats_inc(GW_STAT_CH(GW_STAT_CAN0_TX_TIMEOUT, ch));
			gw_fault_report(GW_FAULT_CAN_TX_TIMEOUT, ch);
		} else if (ret != 0) {
			report_tx_error(ch, ret);
		}
	}
}

int gw_can_tx_enqueue(unsigned int ch, const struct gw_frame *f)
{
	struct gw_can_channel *c;

	if (ch >= GW_CAN_CHANNEL_COUNT) {
		return -EINVAL;
	}
	c = &channels[ch];

	if (!channel_operational((enum gw_can_ch_state)atomic_get(&c->state))) {
		gw_stats_inc(GW_STAT_CH(GW_STAT_CAN0_TXQ_DROP, ch));
		return -ENETDOWN;
	}
	if (k_msgq_put(c->txq, f, K_NO_WAIT) != 0) {
		gw_stats_inc(GW_STAT_CH(GW_STAT_CAN0_TXQ_DROP, ch));
		gw_fault_report(GW_FAULT_TX_QUEUE_OVERFLOW, ch);
		return -ENOBUFS;
	}
	gw_stats_peak(txq_peak_stat[ch], k_msgq_num_used_get(c->txq));
	return 0;
}

enum gw_can_ch_state gw_can_channel_state(unsigned int ch)
{
	struct gw_can_channel *c;
	enum gw_can_ch_state cur;
	enum can_state st;

	if (ch >= GW_CAN_CHANNEL_COUNT) {
		return GW_CH_DOWN;
	}
	c = &channels[ch];
	cur = (enum gw_can_ch_state)atomic_get(&c->state);

	/* Re-read the controller: bxCAN recovers from bus-off on its own and
	 * the driver does not always raise a state callback for the way back
	 * to error-active. Channels that never started stay DOWN.
	 */
	if (cur != GW_CH_DOWN && can_get_state(c->dev, &st, NULL) == 0) {
		cur = map_state(st);
		atomic_set(&c->state, cur);
	}
	return cur;
}

const struct device *gw_can_device(unsigned int ch)
{
	return ch < GW_CAN_CHANNEL_COUNT ? channels[ch].dev : NULL;
}

static int channel_init(unsigned int ch)
{
	struct gw_can_channel *c = &channels[ch];
	const struct can_filter std_all = {.id = 0, .mask = 0, .flags = 0};
	const struct can_filter ext_all = {.id = 0, .mask = 0, .flags = CAN_FILTER_IDE};
	void *arg = (void *)(uintptr_t)ch;
	int std_filter_id;
	int ext_filter_id = -1;
	int ret;

	atomic_set(&c->state, GW_CH_DOWN);

	if (!device_is_ready(c->dev)) {
		LOG_ERR("can%u: device %s not ready", ch, c->dev->name);
		return -ENODEV;
	}

	/* Accept everything in hardware; policy lives in the routing table.
	 * (bxCAN filter banks are scarce and shared between CAN1/CAN2.)
	 */
	std_filter_id = can_add_rx_filter(c->dev, rx_callback, arg, &std_all);
	if (std_filter_id < 0) {
		LOG_ERR("can%u: std filter failed (%d)", ch, std_filter_id);
		return std_filter_id;
	}
	ext_filter_id = can_add_rx_filter(c->dev, rx_callback, arg, &ext_all);
	if (ext_filter_id < 0) {
		LOG_ERR("can%u: ext filter failed (%d)", ch, ext_filter_id);
		ret = ext_filter_id;
		goto remove_filters;
	}
	can_set_state_change_callback(c->dev, state_callback, arg);

	ret = can_start(c->dev);
	if (ret < 0 && ret != -EALREADY) {
		LOG_ERR("can%u: start failed (%d)", ch, ret);
		can_set_state_change_callback(c->dev, NULL, NULL);
		goto remove_filters;
	}
	atomic_set(&c->state, GW_CH_ERROR_ACTIVE);

	k_thread_create(&c->thread, gw_can_tx_stacks[ch],
			K_THREAD_STACK_SIZEOF(gw_can_tx_stacks[ch]), tx_thread, arg, NULL, NULL,
			CONFIG_GW_CAN_TX_THREAD_PRIO, 0, K_NO_WAIT);
	k_thread_name_set(&c->thread, tx_thread_names[ch]);

	LOG_INF("can%u: %s started", ch, c->dev->name);
	return 0;

remove_filters:
	/* Leave a failed channel with no callbacks installed, so nothing from
	 * it can reach the router if the controller later comes up by itself.
	 */
	if (ext_filter_id >= 0) {
		can_remove_rx_filter(c->dev, ext_filter_id);
	}
	can_remove_rx_filter(c->dev, std_filter_id);
	return ret;
}

int gw_can_init(void)
{
	int started = 0;

	for (unsigned int ch = 0; ch < GW_CAN_CHANNEL_COUNT; ch++) {
		int ret = channel_init(ch);

		if (ret == 0) {
			started++;
		} else {
			(void)gw_fault_set_active(GW_FAULT_CAN_INIT, GW_FAULT_DETAIL(ch, -ret));
		}
	}
	return started;
}
