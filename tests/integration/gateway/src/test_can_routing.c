/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Integration: CAN RX (driver callback) -> routing thread -> CAN TX thread
 * -> can_send(), using the production routing table (config/routes.yaml).
 */

#include <zephyr/ztest.h>

#include <gw/gw_can.h>
#include <gw/gw_diag.h>
#include <gw/gw_fault.h>
#include <gw/gw_route.h>
#include <gw/gw_router.h>
#include <gw/gw_stats.h>

#include "harness.h"

static const uint8_t payload8[8] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};

ZTEST_SUITE(can_routing, NULL, NULL, h_reset, NULL, NULL);

/* IT-RT-01: CAN-to-CAN forwarding, data and identifier preserved */
ZTEST(can_routing, test_can0_to_can1_forwarded_once)
{
	h_inject(GW_IF_CAN0, 0x100, 0, 8, payload8);
	h_settle();

	zassert_equal(h_sent_count(), 1, "exactly one copy on CAN");
	const struct h_sent *s = h_sent_at(0);

	zassert_equal(s->ch, GW_IF_CAN1);
	zassert_equal(s->frame.id, 0x100);
	zassert_equal(s->frame.dlc, 8);
	zassert_equal(s->frame.flags, 0);
	zassert_mem_equal(s->frame.data, payload8, 8);

	zassert_equal(gw_stats_get(GW_STAT_CAN0_RX), 1);
	zassert_equal(gw_stats_get(GW_STAT_ROUTE_FORWARDED), 1);
	zassert_equal(gw_stats_get(GW_STAT_CAN1_TX_OK), 1);
	/* the rule also targets eth, but nobody is subscribed */
	zassert_equal(gw_stats_get(GW_STAT_ETH_NO_SUBSCRIBER), 1);
	zassert_equal(gw_stats_route_hits(0), 1);
}

/* IT-RT-02: reverse direction with length window */
ZTEST(can_routing, test_can1_to_can0_length_window)
{
	h_inject(GW_IF_CAN1, 0x210, 0, 4, payload8);
	h_inject(GW_IF_CAN1, 0x210, 0, 5, payload8); /* too long for the rule */
	h_inject(GW_IF_CAN1, 0x210, 0, 0, NULL);     /* too short */
	h_settle();

	zassert_equal(h_sent_count(), 1);
	zassert_equal(h_sent_at(0)->ch, GW_IF_CAN0);
	zassert_equal(gw_stats_get(GW_STAT_ROUTE_UNMATCHED), 2);
}

/* IT-RT-03: unknown identifier is not forwarded */
ZTEST(can_routing, test_unknown_id_not_forwarded)
{
	h_inject(GW_IF_CAN0, 0x555, 0, 8, payload8);
	h_inject(GW_IF_CAN1, 0x100, 0, 8, payload8); /* known id, wrong source bus */
	h_settle();

	zassert_equal(h_sent_count(), 0);
	zassert_equal(gw_stats_get(GW_STAT_ROUTE_UNMATCHED), 2);
	zassert_equal(gw_stats_get(GW_STAT_ROUTE_FORWARDED), 0);
}

/* IT-RT-04: explicit drop rule wins, for data and remote frames */
ZTEST(can_routing, test_drop_rule)
{
	h_inject(GW_IF_CAN0, 0x7E0, 0, 8, payload8);
	h_inject(GW_IF_CAN0, 0x7EF, CAN_FRAME_RTR, 0, NULL);
	h_settle();

	zassert_equal(h_sent_count(), 0);
	zassert_equal(gw_stats_get(GW_STAT_ROUTE_DROPPED_BY_RULE), 2);
	zassert_equal(gw_stats_route_hits(2), 2);
}

/* IT-RT-05: CAN-to-Ethernet (extended identifier) via the stream queue */
ZTEST(can_routing, test_can_to_eth_stream)
{
	const struct gw_diag_peer peer = {.family = 4, .addr = {127, 0, 0, 1}, .port = 5555};
	uint8_t req[8] = {0x47, 0x57, 0x01, 0x10, 0x00, 0x01, 0x00, 0x00}; /* SUBSCRIBE */
	uint8_t resp[64];
	struct gw_frame f;

	zassert_true(gw_diag_handle(req, sizeof(req), &peer, resp, sizeof(resp)) > 0);
	zassert_equal(resp[3], 0x90, "SUBSCRIBE response");

	h_inject(GW_IF_CAN0, 0x18FEF1AB, CAN_FRAME_IDE, 3, payload8);
	h_settle();

	zassert_equal(h_sent_count(), 0, "eth-only rule");
	zassert_ok(gw_diag_stream_dequeue(&f, K_NO_WAIT));
	zassert_equal(f.id, 0x18FEF1AB);
	zassert_equal(f.flags, GW_FRAME_EXT);
	zassert_equal(f.src_if, GW_IF_CAN0);
	zassert_equal(f.len, 3);
	zassert_equal(gw_diag_stream_dequeue(&f, K_NO_WAIT), -ENOMSG, "exactly one copy");
}

/* IT-RT-06: CAN frames to both CAN and Ethernet, one copy each */
ZTEST(can_routing, test_fan_out_no_duplicates)
{
	const struct gw_diag_peer peer = {.family = 4, .addr = {127, 0, 0, 1}, .port = 5555};
	struct gw_frame f;

	zassert_equal(gw_diag_stream_enqueue(&(struct gw_frame){0}), -ENOTCONN,
		      "no subscriber yet");
	uint8_t req[8] = {0x47, 0x57, 0x01, 0x10, 0x00, 0x02, 0x00, 0x00};
	uint8_t resp[64];

	(void)gw_diag_handle(req, sizeof(req), &peer, resp, sizeof(resp));
	h_inject(GW_IF_CAN0, 0x101, 0, 2, payload8);
	h_settle();

	zassert_equal(h_sent_count_on(GW_IF_CAN1), 1);
	zassert_equal(h_sent_count_on(GW_IF_CAN0), 0, "never back to the source bus");
	zassert_ok(gw_diag_stream_dequeue(&f, K_NO_WAIT));
	zassert_equal(gw_diag_stream_dequeue(&f, K_NO_WAIT), -ENOMSG);
	zassert_equal(gw_stats_get(GW_STAT_ROUTE_FORWARDED), 1, "counted once per frame");
}

/* IT-CAN-01: CAN FD and invalid DLC are rejected at the CAN layer */
ZTEST(can_routing, test_invalid_frames_rejected)
{
	h_inject(GW_IF_CAN0, 0x100, CAN_FRAME_FDF, 8, payload8);
	h_inject(GW_IF_CAN0, 0x100, 0, 9, payload8);
	h_settle();

	zassert_equal(h_sent_count(), 0);
	zassert_equal(gw_stats_get(GW_STAT_CAN0_RX), 2, "received but rejected");
	zassert_equal(gw_stats_get(GW_STAT_FRAME_INVALID), 2);
	zassert_equal(gw_fault_count(GW_FAULT_INVALID_FRAME), 2);
	zassert_equal(gw_fault_last().detail & 0xFFFF, GW_ERR_FRAME_LEN);
}

/* IT-CAN-02: remote frames are routed with their own type, no payload */
ZTEST(can_routing, test_rtr_not_matching_data_rule)
{
	h_inject(GW_IF_CAN0, 0x100, CAN_FRAME_RTR, 8, NULL);
	h_settle();
	zassert_equal(h_sent_count(), 0, "engine_status rule is data-only");
	zassert_equal(gw_stats_get(GW_STAT_ROUTE_UNMATCHED), 1);
}

/* IT-RT-07: Ethernet -> CAN permitted only where a rule allows it */
ZTEST(can_routing, test_eth_to_can_policy)
{
	struct gw_frame f = {.id = 0x305, .len = 2, .src_if = GW_IF_ETH, .data = {1, 2}};

	zassert_ok(gw_router_eth_to_can(&f, GW_IF_CAN1));
	zassert_equal(gw_router_eth_to_can(&f, GW_IF_CAN0), -EACCES, "rule only allows can1");
	f.id = 0x310;
	zassert_equal(gw_router_eth_to_can(&f, GW_IF_CAN1), -EACCES, "outside 0x300..0x30F");
	f.id = 0x900;
	zassert_equal(gw_router_eth_to_can(&f, GW_IF_CAN1), -EINVAL, "invalid 11-bit id");
	f.id = 0x305;
	zassert_equal(gw_router_eth_to_can(&f, GW_IF_ETH), -EINVAL, "not a CAN channel");
	f.src_if = GW_IF_CAN0;
	zassert_equal(gw_router_eth_to_can(&f, GW_IF_CAN1), -EINVAL, "must originate on eth");
	h_settle();

	zassert_equal(h_sent_count(), 1);
	zassert_equal(h_sent_at(0)->ch, GW_IF_CAN1);
	zassert_equal(h_sent_at(0)->frame.id, 0x305);
}

/* ST-01: sustained traffic with the routing thread keeping up */
ZTEST(can_routing, test_sustained_traffic_no_loss)
{
	const int total = 2000;

	for (int i = 0; i < total; i++) {
		h_inject(GW_IF_CAN0, 0x100, 0, 8, payload8);
		if ((i % 16) == 15) {
			h_settle(); /* bursts well below queue capacity */
		}
	}
	h_settle();

	zassert_equal(gw_stats_get(GW_STAT_CAN0_RX), total);
	zassert_equal(gw_stats_get(GW_STAT_RXQ_DROP), 0);
	zassert_equal(gw_stats_get(GW_STAT_CAN1_TXQ_DROP), 0);
	zassert_equal(h_sent_count_on(GW_IF_CAN1), total);
	zassert_equal(gw_stats_get(GW_STAT_CAN1_TX_OK), total);
}
