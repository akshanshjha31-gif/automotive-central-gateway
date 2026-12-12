/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Routing thread. CAN RX callbacks push frames into gw_rx_queue (never
 * blocking); this thread pops them, validates, looks up the rule and copies
 * the frame into each destination's own TX/stream queue.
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

/* Set once in gw_router_init() before `table_ready` is raised and never
 * changed afterwards, so readers that check table_ready first need no lock.
 */
static const struct gw_route_table *route_table;
static atomic_t table_ready;
static atomic_t thread_started;

enum gw_status gw_router_init(const struct gw_route_table *t)
{
	int bad_rule = -1;
	int other_rule = -1;
	enum gw_status st = gw_route_table_validate(t, &bad_rule, &other_rule);

	if (st != GW_OK) {
		LOG_ERR("routing table invalid: %s (rule %d, conflicts with %d)", gw_status_str(st),
			bad_rule, other_rule);
		(void)gw_fault_set_active(GW_FAULT_CFG_INVALID, GW_FAULT_DETAIL(st, bad_rule));
		atomic_clear(&table_ready);
		return st;
	}

	route_table = t;
	atomic_set(&table_ready, 1);
	LOG_INF("routing table installed: %u rules", (unsigned int)t->count);
	return GW_OK;
}

bool gw_router_ready(void)
{
	return atomic_get(&table_ready) != 0;
}

const struct gw_route_table *gw_router_table(void)
{
	return gw_router_ready() ? route_table : NULL;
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

/* Look up the rule for an already-validated frame and update the per-rule
 * and unmatched counters. Returns NULL when no rule matches.
 */
static const struct gw_route_rule *match_rule(const struct gw_frame *f)
{
	int idx = gw_route_lookup(route_table, f);

	if (idx == GW_ROUTE_NO_MATCH) {
		gw_stats_inc(GW_STAT_ROUTE_UNMATCHED);
		return NULL;
	}
	gw_stats_route_hit(idx);
	return &route_table->rules[idx];
}

static void deliver(const struct gw_frame *f, uint8_t dst_mask)
{
	for (unsigned int dst = 0; dst < GW_IF_COUNT; dst++) {
		if ((dst_mask & GW_IF_BIT(dst)) == 0U) {
			continue;
		}

		if (GW_IF_IS_CAN(dst)) {
			/* queue-full / bus-off drops are counted inside */
			(void)gw_can_tx_enqueue(dst, f);
		} else if (dst == GW_IF_ETH) {
			if (gw_diag_stream_enqueue(f) == -ENOTCONN) {
				gw_stats_inc(GW_STAT_ETH_NO_SUBSCRIBER);
			}
		}
	}
}

void gw_router_process(const struct gw_frame *f)
{
	const struct gw_route_rule *rule;
	enum gw_status st;

	if (!gw_router_ready()) {
		return;
	}

	st = gw_frame_validate(f);
	if (st != GW_OK) {
		gw_stats_inc(GW_STAT_FRAME_INVALID);
		gw_fault_report(GW_FAULT_INVALID_FRAME, GW_FAULT_DETAIL(f->src_if, st));
		return;
	}

	rule = match_rule(f);
	if (rule == NULL) {
		return;
	}
	if (rule->action == GW_ROUTE_DROP) {
		gw_stats_inc(GW_STAT_ROUTE_DROPPED_BY_RULE);
		return;
	}

	/* The validator guarantees dst_mask never contains src_if, and lookup
	 * is first-match, so every destination gets exactly one copy.
	 */
	gw_stats_inc(GW_STAT_ROUTE_FORWARDED);
	deliver(f, rule->dst_mask);
}

int gw_router_eth_to_can(const struct gw_frame *f, uint8_t dst_if)
{
	const struct gw_route_rule *rule;

	if (!gw_router_ready()) {
		return -EPERM;
	}
	if (f->src_if != GW_IF_ETH || !GW_IF_IS_CAN(dst_if) || gw_frame_validate(f) != GW_OK) {
		return -EINVAL;
	}

	/* A tester may only send what the routing table would forward from
	 * ETH to that channel anyway; there is no separate "diagnostic"
	 * permission path onto the bus.
	 */
	rule = match_rule(f);
	if (rule == NULL) {
		return -EACCES;
	}
	if (rule->action != GW_ROUTE_FORWARD || (rule->dst_mask & GW_IF_BIT(dst_if)) == 0U) {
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

	/* Worst case per frame: one validation, a linear scan of at most
	 * CONFIG_GW_MAX_ROUTES rules and GW_IF_COUNT non-blocking enqueues.
	 */
	for (;;) {
		(void)k_msgq_get(&gw_rx_queue, &f, K_FOREVER);
		gw_router_process(&f);
	}
}

int gw_router_start(void)
{
	if (!gw_router_ready()) {
		return -EPERM;
	}
	if (atomic_set(&thread_started, 1) != 0) {
		return -EALREADY;
	}

	k_thread_create(&router_thread, gw_router_stack, K_THREAD_STACK_SIZEOF(gw_router_stack),
			router_thread_fn, NULL, NULL, NULL, CONFIG_GW_ROUTER_THREAD_PRIO, 0,
			K_NO_WAIT);
	k_thread_name_set(&router_thread, "gw_router");
	return 0;
}
