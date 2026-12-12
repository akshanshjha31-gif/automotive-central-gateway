/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <gw/gw_stats.h>

static atomic_t stats[GW_STAT_COUNT];
static atomic_t route_hits[CONFIG_GW_MAX_ROUTES];

static const char *const stat_names[GW_STAT_COUNT] = {
	[GW_STAT_CAN0_RX] = "can0_rx",
	[GW_STAT_CAN0_TX_OK] = "can0_tx_ok",
	[GW_STAT_CAN0_TX_ERR] = "can0_tx_err",
	[GW_STAT_CAN0_TX_TIMEOUT] = "can0_tx_timeout",
	[GW_STAT_CAN0_TXQ_DROP] = "can0_txq_drop",
	[GW_STAT_CAN1_RX] = "can1_rx",
	[GW_STAT_CAN1_TX_OK] = "can1_tx_ok",
	[GW_STAT_CAN1_TX_ERR] = "can1_tx_err",
	[GW_STAT_CAN1_TX_TIMEOUT] = "can1_tx_timeout",
	[GW_STAT_CAN1_TXQ_DROP] = "can1_txq_drop",
	[GW_STAT_RXQ_DROP] = "rxq_drop",
	[GW_STAT_FRAME_INVALID] = "frame_invalid",
	[GW_STAT_ROUTE_FORWARDED] = "route_forwarded",
	[GW_STAT_ROUTE_DROPPED_BY_RULE] = "route_dropped_by_rule",
	[GW_STAT_ROUTE_UNMATCHED] = "route_unmatched",
	[GW_STAT_ETH_STREAM_TX] = "eth_stream_tx",
	[GW_STAT_ETH_STREAM_DROP] = "eth_stream_drop",
	[GW_STAT_ETH_NO_SUBSCRIBER] = "eth_no_subscriber",
	[GW_STAT_DIAG_RX] = "diag_rx",
	[GW_STAT_DIAG_TX] = "diag_tx",
	[GW_STAT_DIAG_INVALID] = "diag_invalid",
	[GW_STAT_DIAG_NACK] = "diag_nack",
	[GW_STAT_ETH_CAN_SEND_OK] = "eth_can_send_ok",
	[GW_STAT_ETH_CAN_SEND_DENIED] = "eth_can_send_denied",
	[GW_STAT_RXQ_PEAK] = "rxq_peak",
	[GW_STAT_CAN0_TXQ_PEAK] = "can0_txq_peak",
	[GW_STAT_CAN1_TXQ_PEAK] = "can1_txq_peak",
	[GW_STAT_STREAMQ_PEAK] = "streamq_peak",
};

BUILD_ASSERT(GW_STAT_CAN_STRIDE == GW_STAT_CAN1_TXQ_DROP - GW_STAT_CAN0_TXQ_DROP,
	     "per-channel stat blocks must have identical layout");

void gw_stats_inc(enum gw_stat s)
{
	if ((unsigned int)s < GW_STAT_COUNT) {
		(void)atomic_inc(&stats[s]);
	}
}

void gw_stats_add(enum gw_stat s, uint32_t n)
{
	if ((unsigned int)s < GW_STAT_COUNT) {
		(void)atomic_add(&stats[s], (atomic_val_t)n);
	}
}

uint32_t gw_stats_get(enum gw_stat s)
{
	return ((unsigned int)s < GW_STAT_COUNT) ? (uint32_t)atomic_get(&stats[s]) : 0U;
}

void gw_stats_peak(enum gw_stat s, uint32_t value)
{
	if ((unsigned int)s >= GW_STAT_COUNT) {
		return;
	}
	/* Lock-free max. A failed CAS means another context changed the value
	 * in between; re-read and retry. Peaks only grow, so the loop exits
	 * after at most a few retries, and we never disable interrupts.
	 */
	for (;;) {
		atomic_val_t cur = atomic_get(&stats[s]);

		if ((uint32_t)cur >= value || atomic_cas(&stats[s], cur, (atomic_val_t)value)) {
			return;
		}
	}
}

void gw_stats_reset(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(stats); i++) {
		atomic_clear(&stats[i]);
	}
	for (size_t i = 0; i < ARRAY_SIZE(route_hits); i++) {
		atomic_clear(&route_hits[i]);
	}
}

void gw_stats_route_hit(int rule_index)
{
	if (rule_index >= 0 && rule_index < CONFIG_GW_MAX_ROUTES) {
		(void)atomic_inc(&route_hits[rule_index]);
	}
}

uint32_t gw_stats_route_hits(int rule_index)
{
	if (rule_index >= 0 && rule_index < CONFIG_GW_MAX_ROUTES) {
		return (uint32_t)atomic_get(&route_hits[rule_index]);
	}
	return 0U;
}

const char *gw_stat_name(enum gw_stat s)
{
	return ((unsigned int)s < GW_STAT_COUNT && stat_names[s] != NULL) ? stat_names[s]
									  : "unknown";
}
