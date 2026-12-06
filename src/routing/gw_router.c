/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <gw/gw_can.h>
#include <gw/gw_diag.h>
#include <gw/gw_fault.h>
#include <gw/gw_frame.h>
#include <gw/gw_router.h>
#include <gw/gw_stats.h>

LOG_MODULE_REGISTER(gw_router, CONFIG_GW_LOG_LEVEL);

K_MSGQ_DEFINE(gw_rx_queue, sizeof(struct gw_frame), CONFIG_GW_RX_QUEUE_LEN, 4);
K_THREAD_STACK_DEFINE(gw_router_stack, CONFIG_GW_ROUTER_STACK_SIZE);

static struct k_thread router_thread;
static const struct gw_route_table *table; /* written once before start */
static atomic_t ready;
static atomic_t started;

enum gw_status gw_router_init(const struct gw_route_table *t)
{
	int bad = -1;
	int other = -1;
	enum gw_status st = gw_route_table_validate(t, &bad, &other);

	if (st != GW_OK) {
		LOG_ERR("routing table invalid: %s (rule %d, conflicts with %d)", gw_status_str(st),
			bad, other);
		(void)gw_fault_set_active(GW_FAULT_CFG_INVALID,
					  ((uint32_t)st << 16) | ((uint32_t)bad & 0xFFFFU));
		atomic_clear(&ready);
		return st;
	}
	table = t;
	atomic_set(&ready, 1);
	LOG_INF("routing table installed: %u rules", (unsigned int)t->count);
	return GW_OK;
}

bool gw_router_ready(void)
{
	return atomic_get(&ready) != 0;
}

const struct gw_route_table *gw_router_table(void)
{
	return gw_router_ready() ? table : NULL;
}

int gw_router_submit(const struct gw_frame *f)
{
	if (k_msgq_put(&gw_rx_queue, f, K_NO_WAIT) != 0) {
		gw_stats_inc(GW_STAT_RXQ_DROP);
		gw_fault_report(GW_FAULT_RX_QUEUE_OVERFLOW, f->src_if);
		return -ENOBUFS;
	}
	gw_stats_peak(GW_STAT_RXQ_PEAK, k_msgq_num_used_get(&gw_rx_queue));
	return 0;
}

static void deliver(const struct gw_frame *f, uint8_t dst_mask)
{
	for (unsigned int i = 0; i < GW_IF_COUNT; i++) {
		if ((dst_mask & GW_IF_BIT(i)) == 0U) {
			continue;
		}
		if (GW_IF_IS_CAN(i)) {
			(void)gw_can_tx_enqueue(i, f); /* failures counted there */
		} else if (i == GW_IF_ETH) {
			int ret = gw_diag_stream_enqueue(f);

			if (ret == -ENOTCONN) {
				gw_stats_inc(GW_STAT_ETH_NO_SUBSCRIBER);
			}
		}
	}
}

void gw_router_process(const struct gw_frame *f)
{
	enum gw_status st;
	int idx;
	const struct gw_route_rule *r;

	if (!gw_router_ready()) {
		return;
	}
	st = gw_frame_validate(f);
	if (st != GW_OK) {
		gw_stats_inc(GW_STAT_FRAME_INVALID);
		gw_fault_report(GW_FAULT_INVALID_FRAME, ((uint32_t)f->src_if << 16) | st);
		return;
	}

	idx = gw_route_lookup(table, f);
	if (idx == GW_ROUTE_NO_MATCH) {
		gw_stats_inc(GW_STAT_ROUTE_UNMATCHED);
		return;
	}
	gw_stats_route_hit(idx);
	r = &table->rules[idx];
	if (r->action == GW_ROUTE_DROP) {
		gw_stats_inc(GW_STAT_ROUTE_DROPPED_BY_RULE);
		return;
	}
	gw_stats_inc(GW_STAT_ROUTE_FORWARDED);
	/* Validated: dst_mask never contains src_if, and a frame matches at
	 * most one rule, so each destination receives at most one copy.
	 */
	deliver(f, r->dst_mask);
}

int gw_router_eth_to_can(const struct gw_frame *f, uint8_t dst_if)
{
	int idx;
	const struct gw_route_rule *r;

	if (!gw_router_ready()) {
		return -EPERM;
	}
	if (f->src_if != GW_IF_ETH || !GW_IF_IS_CAN(dst_if) || gw_frame_validate(f) != GW_OK) {
		return -EINVAL;
	}
	idx = gw_route_lookup(table, f);
	if (idx == GW_ROUTE_NO_MATCH) {
		gw_stats_inc(GW_STAT_ROUTE_UNMATCHED);
		return -EACCES;
	}
	gw_stats_route_hit(idx);
	r = &table->rules[idx];
	if (r->action != GW_ROUTE_FORWARD || (r->dst_mask & GW_IF_BIT(dst_if)) == 0U) {
		gw_stats_inc(GW_STAT_ROUTE_DROPPED_BY_RULE);
		return -EACCES;
	}
	gw_stats_inc(GW_STAT_ROUTE_FORWARDED);
	return gw_can_tx_enqueue(dst_if, f);
}

static void router_thread_fn(void *p1, void *p2, void *p3)
{
	struct gw_frame f;

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	for (;;) {
		(void)k_msgq_get(&gw_rx_queue, &f, K_FOREVER);
		/* Bounded work per frame: one validation, one linear lookup over
		 * at most CONFIG_GW_MAX_ROUTES rules, at most GW_IF_COUNT
		 * non-blocking enqueues.
		 */
		gw_router_process(&f);
	}
}

int gw_router_start(void)
{
	if (!gw_router_ready()) {
		return -EPERM;
	}
	if (atomic_set(&started, 1) != 0) {
		return -EALREADY;
	}
	k_thread_create(&router_thread, gw_router_stack, K_THREAD_STACK_SIZEOF(gw_router_stack),
			router_thread_fn, NULL, NULL, NULL, CONFIG_GW_ROUTER_THREAD_PRIO, 0,
			K_NO_WAIT);
	k_thread_name_set(&router_thread, "gw_router");
	return 0;
}
