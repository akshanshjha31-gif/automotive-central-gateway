/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Integration: fault detection, reporting and recovery.
 */

#include <zephyr/ztest.h>

#include <gw/gw_can.h>
#include <gw/gw_diag.h>
#include <gw/gw_fault.h>
#include <gw/gw_health.h>
#include <gw/gw_router.h>
#include <gw/gw_stats.h>

#include "harness.h"

static const uint8_t payload8[8] = {1, 2, 3, 4, 5, 6, 7, 8};

ZTEST_SUITE(faults, NULL, NULL, h_reset, NULL, NULL);

/* FT-01: completion error reported by the controller */
ZTEST(faults, test_tx_completion_error)
{
	h_set_send_mode(H_SEND_CB_ERROR, -EIO);
	h_inject(GW_IF_CAN0, 0x100, 0, 8, payload8);
	h_settle();

	zassert_equal(gw_stats_get(GW_STAT_CAN1_TX_ERR), 1);
	zassert_equal(gw_stats_get(GW_STAT_CAN1_TX_OK), 0);
	zassert_equal(gw_fault_count(GW_FAULT_CAN_TX_ERROR), 1);
	zassert_equal(gw_fault_last().detail, (1U << 16) | EIO, "channel 1, errno EIO");
}

/* FT-02: no free TX mailbox within the bounded timeout */
ZTEST(faults, test_tx_timeout)
{
	h_set_send_mode(H_SEND_RETURN_ERROR, -EAGAIN);
	h_inject(GW_IF_CAN0, 0x100, 0, 8, payload8);
	h_settle();

	zassert_equal(gw_stats_get(GW_STAT_CAN1_TX_TIMEOUT), 1);
	zassert_equal(gw_fault_count(GW_FAULT_CAN_TX_TIMEOUT), 1);
}

/* FT-03: synchronous send failure (e.g. controller reports network down) */
ZTEST(faults, test_tx_send_rejected)
{
	h_set_send_mode(H_SEND_RETURN_ERROR, -ENETDOWN);
	h_inject(GW_IF_CAN0, 0x100, 0, 8, payload8);
	h_settle();

	zassert_equal(gw_stats_get(GW_STAT_CAN1_TX_ERR), 1);
	zassert_equal(gw_fault_count(GW_FAULT_CAN_TX_ERROR), 1);
}

/* FT-04: transmission recovers once the fault is gone */
ZTEST(faults, test_tx_recovers_after_error)
{
	h_set_send_mode(H_SEND_RETURN_ERROR, -EIO);
	h_inject(GW_IF_CAN0, 0x100, 0, 8, payload8);
	h_settle();
	h_set_send_mode(H_SEND_OK, 0);
	h_inject(GW_IF_CAN0, 0x100, 0, 8, payload8);
	h_settle();

	zassert_equal(gw_stats_get(GW_STAT_CAN1_TX_ERR), 1);
	zassert_equal(gw_stats_get(GW_STAT_CAN1_TX_OK), 1);
}

/* ST-02: receive queue overflow under a burst faster than routing */
ZTEST(faults, test_rx_queue_overflow)
{
	const int burst = CONFIG_GW_RX_QUEUE_LEN + 36;

	/* The test thread is cooperative (priority < 0): the routing thread
	 * cannot run until we sleep, so the burst arrives "at once" like a
	 * flood of RX interrupts. The routing thread is blocked in
	 * k_msgq_get(), so the first frame is handed to it directly: the
	 * effective capacity is CONFIG_GW_RX_QUEUE_LEN + 1.
	 */
	const int accepted = CONFIG_GW_RX_QUEUE_LEN + 1;
	for (int i = 0; i < burst; i++) {
		h_inject(GW_IF_CAN0, 0x555, 0, 1, payload8);
	}
	zassert_equal(gw_stats_get(GW_STAT_RXQ_DROP), burst - accepted);
	zassert_equal(gw_stats_get(GW_STAT_RXQ_PEAK), CONFIG_GW_RX_QUEUE_LEN);
	zassert_equal(gw_fault_count(GW_FAULT_RX_QUEUE_OVERFLOW), burst - accepted);
	h_settle();

	/* Queued frames are still processed; system keeps working */
	zassert_equal(gw_stats_get(GW_STAT_ROUTE_UNMATCHED), accepted);
	h_inject(GW_IF_CAN0, 0x100, 0, 8, payload8);
	h_settle();
	zassert_equal(h_sent_count_on(GW_IF_CAN1), 1, "recovered after overload");
}

/* ST-03: transmit queue overflow (destination slower than source) */
ZTEST(faults, test_tx_queue_overflow)
{
	const struct gw_frame f = {.id = 0x100, .len = 8, .src_if = GW_IF_CAN0};
	const int burst = CONFIG_GW_CAN_TX_QUEUE_LEN + 10;

	/* Route synchronously in this (cooperative) thread so the TX thread
	 * cannot drain the queue in between. As for RX, the blocked TX thread
	 * takes the first frame directly: capacity is QUEUE_LEN + 1.
	 */
	const int accepted = CONFIG_GW_CAN_TX_QUEUE_LEN + 1;
	for (int i = 0; i < burst; i++) {
		gw_router_process(&f);
	}
	zassert_equal(gw_stats_get(GW_STAT_CAN1_TXQ_DROP), burst - accepted);
	zassert_equal(gw_stats_get(GW_STAT_CAN1_TXQ_PEAK), CONFIG_GW_CAN_TX_QUEUE_LEN);
	zassert_equal(gw_fault_count(GW_FAULT_TX_QUEUE_OVERFLOW), burst - accepted);
	h_settle();
	zassert_equal(h_sent_count_on(GW_IF_CAN1), accepted);
}

/* FT-05: bus-off is reported, TX is suspended, recovery clears the fault */
ZTEST(faults, test_bus_off_and_recovery)
{
	gw_health_poll();
	zassert_equal(gw_health_state(), GW_SYS_RUNNING);

	h_set_state(GW_IF_CAN1, CAN_STATE_BUS_OFF);
	zassert_true(gw_fault_is_active(GW_FAULT_CAN_BUS_OFF));
	zassert_equal(gw_fault_last().detail, GW_IF_CAN1);
	gw_health_poll();
	zassert_equal(gw_health_state(), GW_SYS_DEGRADED);
	zassert_equal(gw_can_channel_state(GW_IF_CAN1), GW_CH_BUS_OFF);

	/* Frames for the bus-off channel are discarded (counted), not queued */
	h_inject(GW_IF_CAN0, 0x100, 0, 8, payload8);
	h_settle();
	zassert_equal(h_sent_count(), 0);
	zassert_equal(gw_stats_get(GW_STAT_CAN1_TXQ_DROP), 1);

	/* Other channel unaffected */
	h_inject(GW_IF_CAN1, 0x210, 0, 1, payload8);
	h_settle();
	zassert_equal(h_sent_count_on(GW_IF_CAN0), 1);

	/* Controller recovers (automatic bus-off recovery in the driver) */
	h_set_state(GW_IF_CAN1, CAN_STATE_ERROR_ACTIVE);
	gw_health_poll();
	zassert_false(gw_fault_is_active(GW_FAULT_CAN_BUS_OFF));
	zassert_equal(gw_health_state(), GW_SYS_RUNNING);
	zassert_equal(gw_fault_count(GW_FAULT_CAN_BUS_OFF), 1, "history kept");

	h_inject(GW_IF_CAN0, 0x100, 0, 8, payload8);
	h_settle();
	zassert_equal(h_sent_count_on(GW_IF_CAN1), 1, "forwarding resumed");
}

/* FT-06: recovery detected by polling even if no callback reports it */
ZTEST(faults, test_bus_off_recovery_detected_by_polling)
{
	h_set_state(GW_IF_CAN0, CAN_STATE_BUS_OFF);
	gw_health_poll();
	zassert_equal(gw_health_state(), GW_SYS_DEGRADED);

	/* Change the state silently (no callback), as some controllers do */
	h_set_state_silent(GW_IF_CAN0, CAN_STATE_ERROR_ACTIVE);
	gw_health_poll();
	zassert_equal(gw_health_state(), GW_SYS_RUNNING);
	zassert_equal(gw_can_channel_state(GW_IF_CAN0), GW_CH_ERROR_ACTIVE);
}

/* FT-07: error-passive degrades but still forwards */
ZTEST(faults, test_error_passive_degraded_but_forwarding)
{
	h_set_state(GW_IF_CAN1, CAN_STATE_ERROR_PASSIVE);
	gw_health_poll();
	zassert_true(gw_fault_is_active(GW_FAULT_CAN_ERROR_PASSIVE));
	zassert_equal(gw_health_state(), GW_SYS_DEGRADED);

	h_inject(GW_IF_CAN0, 0x100, 0, 8, payload8);
	h_settle();
	zassert_equal(h_sent_count_on(GW_IF_CAN1), 1);

	h_set_state(GW_IF_CAN1, CAN_STATE_ERROR_ACTIVE);
	gw_health_poll();
	zassert_false(gw_fault_is_active(GW_FAULT_CAN_ERROR_PASSIVE));
}

/* FT-08: an invalid table is refused at runtime and forwarding stops */
ZTEST(faults, test_invalid_table_refused)
{
	static const struct gw_route_rule loop[] = {
		{.name = "a",
		 .id = 0x100,
		 .mask = 0x7FF,
		 .src_if = GW_IF_CAN0,
		 .action = GW_ROUTE_FORWARD,
		 .dst_mask = GW_IF_BIT(GW_IF_CAN1),
		 .max_len = 8},
		{.name = "b",
		 .id = 0x100,
		 .mask = 0x7FF,
		 .src_if = GW_IF_CAN1,
		 .action = GW_ROUTE_FORWARD,
		 .dst_mask = GW_IF_BIT(GW_IF_CAN0),
		 .max_len = 8},
	};
	static const struct gw_route_table bad = {.rules = loop, .count = 2};

	zassert_equal(gw_router_init(&bad), GW_ERR_CFG_LOOP);
	zassert_true(gw_fault_is_active(GW_FAULT_CFG_INVALID));
	zassert_false(gw_router_ready());
	zassert_equal(gw_fault_last().detail, ((uint32_t)GW_ERR_CFG_LOOP << 16) | 1U);

	h_inject(GW_IF_CAN0, 0x100, 0, 8, payload8);
	h_settle();
	zassert_equal(h_sent_count(), 0, "nothing forwarded without a valid table");

	struct gw_frame f = {.id = 0x305, .len = 1, .src_if = GW_IF_ETH};

	zassert_equal(gw_router_eth_to_can(&f, GW_IF_CAN1), -EPERM);

	/* Restore for the remaining tests */
	zassert_equal(gw_router_init(&gw_routes_default), GW_OK);
}
