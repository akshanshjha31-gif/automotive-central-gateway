/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Integration: start-up with an invalid routing table (REQ-CFG-02,
 * REQ-FLT-03). The gateway must enter SAFE state, must not start the CAN
 * controllers, must keep diagnostics available and report the fault.
 */

#include <zephyr/drivers/can/can_fake.h>
#include <zephyr/fff.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/ztest.h>

#include <gw/gw_app.h>
#include <gw/gw_diag.h>
#include <gw/gw_diag_proto.h>
#include <gw/gw_fault.h>
#include <gw/gw_health.h>
#include <gw/gw_router.h>

DEFINE_FFF_GLOBALS;

/* Shadowed rule: second rule can never match */
static const struct gw_route_rule bad_rules[] = {
	{.name = "all",
	 .id = 0x100,
	 .mask = 0x700,
	 .src_if = GW_IF_CAN0,
	 .frame_type = GW_MATCH_ANY,
	 .action = GW_ROUTE_FORWARD,
	 .dst_mask = GW_IF_BIT(GW_IF_ETH),
	 .max_len = 8},
	{.name = "dead",
	 .id = 0x123,
	 .mask = 0x7FF,
	 .src_if = GW_IF_CAN0,
	 .frame_type = GW_MATCH_DATA,
	 .action = GW_ROUTE_FORWARD,
	 .dst_mask = GW_IF_BIT(GW_IF_CAN1),
	 .max_len = 8},
};
static const struct gw_route_table bad_table = {.rules = bad_rules, .count = 2};

ZTEST_SUITE(safe_state, NULL, NULL, NULL, NULL, NULL);

ZTEST(safe_state, test_invalid_config_enters_safe_state)
{
	const struct gw_diag_peer peer = {.family = 4, .addr = {127, 0, 0, 1}, .port = 1};
	uint8_t req[GW_DIAG_MAX_PACKET];
	uint8_t resp[GW_DIAG_MAX_PACKET];
	struct gw_frame f = {.id = 0x300, .len = 1};
	size_t n;

	zassert_equal(gw_app_init(&bad_table), -EINVAL);

	/* No forwarding resources started */
	zassert_false(gw_router_ready());
	zassert_equal(fake_can_start_fake.call_count, 0, "CAN must not be started");
	zassert_equal(fake_can_add_rx_filter_fake.call_count, 0, "no RX filters");

	/* State and fault visible locally ... */
	zassert_equal(gw_health_state(), GW_SYS_SAFE);
	zassert_true(gw_fault_is_active(GW_FAULT_CFG_INVALID));
	zassert_equal(gw_fault_last().detail, ((uint32_t)GW_ERR_CFG_SHADOWED << 16) | 1U);

	/* ... and over diagnostics, which stay available */
	n = gw_diag_write_hdr(req, sizeof(req), GW_DIAG_GET_STATUS, 1, 0);
	zassert_equal(gw_diag_handle(req, n, &peer, resp, sizeof(resp)), GW_DIAG_HDR_LEN + 32);
	zassert_equal(resp[8], GW_SYS_SAFE);
	zassert_equal(resp[9], 0, "can0 DOWN (never started)");
	zassert_true(sys_get_be32(&resp[12]) & BIT(GW_FAULT_CFG_INVALID));
	zassert_equal(resp[37], 0, "no routes installed");

	/* Ethernet-to-CAN refused */
	n = gw_diag_write_hdr(req, sizeof(req), GW_DIAG_CAN_SEND, 2, 9);
	n += gw_diag_encode_frame_body(&req[n], sizeof(req) - n, GW_IF_CAN1, &f);
	zassert_equal(gw_diag_handle(req, n, &peer, resp, sizeof(resp)), GW_DIAG_HDR_LEN + 2);
	zassert_equal(resp[3], GW_DIAG_NACK);
	zassert_equal(resp[9], GW_DIAG_E_NOT_READY);

	/* SAFE is latched: periodic health sampling does not leave it */
	gw_health_poll();
	zassert_equal(gw_health_state(), GW_SYS_SAFE);
}
