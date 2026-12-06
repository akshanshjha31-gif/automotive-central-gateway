/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Communication statistics.
 *
 * Concurrency: every counter is an atomic_t, so it may be updated from ISR
 * context (CAN RX/TX callbacks) and any thread without locks.
 *
 * Overflow policy: event counters are 32-bit and WRAP modulo 2^32 (like an
 * SNMP Counter32). Consumers compute deltas with unsigned subtraction.
 * At 8,000 frames/s (a saturated 1 Mbit/s classic CAN bus) a counter wraps
 * after about 6.2 days. "PEAK" entries are high-water-mark gauges, not
 * counters, and never exceed their queue capacity.
 */

#ifndef GW_STATS_H_
#define GW_STATS_H_

#include <zephyr/sys/atomic.h>
#include <gw/gw_types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Order and values are part of the diagnostic protocol (GET_STATS). */
enum gw_stat {
	GW_STAT_CAN0_RX = 0,
	GW_STAT_CAN0_TX_OK,
	GW_STAT_CAN0_TX_ERR,
	GW_STAT_CAN0_TX_TIMEOUT,
	GW_STAT_CAN0_TXQ_DROP,
	GW_STAT_CAN1_RX,
	GW_STAT_CAN1_TX_OK,
	GW_STAT_CAN1_TX_ERR,
	GW_STAT_CAN1_TX_TIMEOUT,
	GW_STAT_CAN1_TXQ_DROP,
	GW_STAT_RXQ_DROP,
	GW_STAT_FRAME_INVALID,
	GW_STAT_ROUTE_FORWARDED,
	GW_STAT_ROUTE_DROPPED_BY_RULE,
	GW_STAT_ROUTE_UNMATCHED,
	GW_STAT_ETH_STREAM_TX,
	GW_STAT_ETH_STREAM_DROP,
	GW_STAT_ETH_NO_SUBSCRIBER,
	GW_STAT_DIAG_RX,
	GW_STAT_DIAG_TX,
	GW_STAT_DIAG_INVALID,
	GW_STAT_DIAG_NACK,
	GW_STAT_ETH_CAN_SEND_OK,
	GW_STAT_ETH_CAN_SEND_DENIED,
	GW_STAT_RXQ_PEAK,
	GW_STAT_CAN0_TXQ_PEAK,
	GW_STAT_CAN1_TXQ_PEAK,
	GW_STAT_STREAMQ_PEAK,
	GW_STAT_COUNT
};

/* Per-channel stat helpers: channel c in 0..GW_CAN_CHANNEL_COUNT-1 */
#define GW_STAT_CAN_STRIDE   (GW_STAT_CAN1_RX - GW_STAT_CAN0_RX)
#define GW_STAT_CH(base0, c) ((enum gw_stat)((base0) + (c) * GW_STAT_CAN_STRIDE))

void gw_stats_inc(enum gw_stat s);
void gw_stats_add(enum gw_stat s, uint32_t n);
uint32_t gw_stats_get(enum gw_stat s);
/** Raise a high-water-mark gauge to @p value if larger (lock-free). */
void gw_stats_peak(enum gw_stat s, uint32_t value);
void gw_stats_reset(void);

/* Per-route hit counters (index = rule index), same wrap policy. */
void gw_stats_route_hit(int rule_index);
uint32_t gw_stats_route_hits(int rule_index);

const char *gw_stat_name(enum gw_stat s);

#ifdef __cplusplus
}
#endif

#endif /* GW_STATS_H_ */
