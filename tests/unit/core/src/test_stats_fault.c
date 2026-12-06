/*
 * SPDX-License-Identifier: Apache-2.0
 * Unit tests: counters and fault records (REQ-HLT-02, REQ-HLT-03, REQ-FLT-01).
 */

#include <string.h>
#include <zephyr/ztest.h>
#include <gw/gw_fault.h>
#include <gw/gw_stats.h>

static void reset(void *f)
{
	ARG_UNUSED(f);
	gw_stats_reset();
	gw_fault_reset_counters();
	for (int i = 1; i < GW_FAULT_COUNT; i++) {
		(void)gw_fault_clear_active((enum gw_fault)i);
	}
}

ZTEST_SUITE(gw_stats_fault, NULL, NULL, reset, NULL, NULL);

ZTEST(gw_stats_fault, test_counter_inc_add_get)
{
	gw_stats_inc(GW_STAT_CAN0_RX);
	gw_stats_add(GW_STAT_CAN0_RX, 4);
	zassert_equal(gw_stats_get(GW_STAT_CAN0_RX), 5);
	zassert_equal(gw_stats_get(GW_STAT_CAN1_RX), 0);
}

ZTEST(gw_stats_fault, test_counter_wraps_modulo_2_32)
{
	gw_stats_add(GW_STAT_DIAG_RX, UINT32_MAX);
	zassert_equal(gw_stats_get(GW_STAT_DIAG_RX), UINT32_MAX);
	gw_stats_inc(GW_STAT_DIAG_RX);
	zassert_equal(gw_stats_get(GW_STAT_DIAG_RX), 0, "documented policy: wrap");
	gw_stats_add(GW_STAT_DIAG_RX, 3);
	/* consumers use unsigned deltas across the wrap */
	zassert_equal((uint32_t)(gw_stats_get(GW_STAT_DIAG_RX) - UINT32_MAX), 4);
}

ZTEST(gw_stats_fault, test_per_channel_macro)
{
	zassert_equal(GW_STAT_CH(GW_STAT_CAN0_TX_OK, 1), GW_STAT_CAN1_TX_OK);
	zassert_equal(GW_STAT_CH(GW_STAT_CAN0_TXQ_DROP, 1), GW_STAT_CAN1_TXQ_DROP);
}

ZTEST(gw_stats_fault, test_peak_is_monotonic_gauge)
{
	gw_stats_peak(GW_STAT_RXQ_PEAK, 3);
	gw_stats_peak(GW_STAT_RXQ_PEAK, 10);
	gw_stats_peak(GW_STAT_RXQ_PEAK, 7);
	zassert_equal(gw_stats_get(GW_STAT_RXQ_PEAK), 10);
}

ZTEST(gw_stats_fault, test_out_of_range_ignored)
{
	gw_stats_inc(GW_STAT_COUNT);
	zassert_equal(gw_stats_get(GW_STAT_COUNT), 0);
	gw_stats_route_hit(-1);
	gw_stats_route_hit(CONFIG_GW_MAX_ROUTES);
	zassert_equal(gw_stats_route_hits(CONFIG_GW_MAX_ROUTES), 0);
	zassert_str_equal(gw_stat_name(GW_STAT_COUNT), "unknown");
}

ZTEST(gw_stats_fault, test_every_stat_has_a_name)
{
	for (int i = 0; i < GW_STAT_COUNT; i++) {
		zassert_true(strcmp(gw_stat_name((enum gw_stat)i), "unknown") != 0, "stat %d", i);
	}
}

ZTEST(gw_stats_fault, test_route_hits)
{
	gw_stats_route_hit(2);
	gw_stats_route_hit(2);
	zassert_equal(gw_stats_route_hits(2), 2);
	gw_stats_reset();
	zassert_equal(gw_stats_route_hits(2), 0);
}

ZTEST(gw_stats_fault, test_event_fault_counts_every_occurrence)
{
	gw_fault_report(GW_FAULT_INVALID_FRAME, 0x10003);
	gw_fault_report(GW_FAULT_INVALID_FRAME, 0x10004);
	zassert_equal(gw_fault_count(GW_FAULT_INVALID_FRAME), 2);
	zassert_equal(gw_fault_total(), 2);
	zassert_false(gw_fault_is_active(GW_FAULT_INVALID_FRAME), "events are never active");

	struct gw_fault_record last = gw_fault_last();

	zassert_equal(last.code, GW_FAULT_INVALID_FRAME);
	zassert_equal(last.detail, 0x10004);
}

ZTEST(gw_stats_fault, test_condition_fault_counts_transitions_only)
{
	zassert_true(gw_fault_set_active(GW_FAULT_CAN_BUS_OFF, 1));
	zassert_false(gw_fault_set_active(GW_FAULT_CAN_BUS_OFF, 1), "already active");
	zassert_equal(gw_fault_count(GW_FAULT_CAN_BUS_OFF), 1);
	zassert_equal(gw_fault_active_mask(), BIT(GW_FAULT_CAN_BUS_OFF));
	zassert_true(gw_fault_clear_active(GW_FAULT_CAN_BUS_OFF));
	zassert_false(gw_fault_clear_active(GW_FAULT_CAN_BUS_OFF));
	zassert_true(gw_fault_set_active(GW_FAULT_CAN_BUS_OFF, 1), "re-occurrence");
	zassert_equal(gw_fault_count(GW_FAULT_CAN_BUS_OFF), 2);
}

ZTEST(gw_stats_fault, test_reset_keeps_active_faults)
{
	(void)gw_fault_set_active(GW_FAULT_ETH_LINK_DOWN, 0);
	gw_fault_reset_counters();
	zassert_equal(gw_fault_total(), 0);
	zassert_equal(gw_fault_last().code, GW_FAULT_NONE);
	zassert_true(gw_fault_is_active(GW_FAULT_ETH_LINK_DOWN));
}

ZTEST(gw_stats_fault, test_invalid_codes_rejected)
{
	gw_fault_report(GW_FAULT_NONE, 0);
	gw_fault_report(GW_FAULT_COUNT, 0);
	zassert_false(gw_fault_set_active(GW_FAULT_COUNT, 0));
	zassert_equal(gw_fault_total(), 0);
	zassert_str_equal(gw_fault_str(GW_FAULT_COUNT), "UNKNOWN");
	zassert_str_equal(gw_fault_str(GW_FAULT_CAN_BUS_OFF), "CAN_BUS_OFF");
}

#define HAMMER_N 20000

static void hammer(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	for (int i = 0; i < HAMMER_N; i++) {
		gw_stats_inc(GW_STAT_ROUTE_FORWARDED);
		if ((i & 0xFF) == 0) {
			k_yield();
		}
	}
}

K_THREAD_STACK_DEFINE(hammer_stack1, 1024);
K_THREAD_STACK_DEFINE(hammer_stack2, 1024);

ZTEST(gw_stats_fault, test_concurrent_increments_not_lost)
{
	/* Two threads of equal priority plus the test thread increment the
	 * same counter, interleaved by k_yield(); no update may be lost.
	 */
	static struct k_thread t1, t2;
	k_tid_t a = k_thread_create(&t1, hammer_stack1, K_THREAD_STACK_SIZEOF(hammer_stack1),
				    hammer, NULL, NULL, NULL, K_PRIO_PREEMPT(1), 0, K_NO_WAIT);
	k_tid_t b = k_thread_create(&t2, hammer_stack2, K_THREAD_STACK_SIZEOF(hammer_stack2),
				    hammer, NULL, NULL, NULL, K_PRIO_PREEMPT(1), 0, K_NO_WAIT);

	hammer(NULL, NULL, NULL);
	zassert_ok(k_thread_join(a, K_FOREVER));
	zassert_ok(k_thread_join(b, K_FOREVER));
	zassert_equal(gw_stats_get(GW_STAT_ROUTE_FORWARDED), 3 * HAMMER_N);
}
