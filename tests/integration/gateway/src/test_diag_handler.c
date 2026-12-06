/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Integration: diagnostic request handling against the live gateway
 * (status reporting, statistics, subscription lease, Ethernet -> CAN).
 * Transport independent: the UDP layer is tested end to end on the host.
 */

#include <string.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/ztest.h>

#include <gw/gw_diag.h>
#include <gw/gw_diag_proto.h>
#include <gw/gw_fault.h>
#include <gw/gw_health.h>
#include <gw/gw_stats.h>

#include "harness.h"

static const struct gw_diag_peer tester = {.family = 4, .addr = {10, 0, 0, 2}, .port = 40000};
static const struct gw_diag_peer other = {.family = 4, .addr = {10, 0, 0, 3}, .port = 40000};

static uint8_t resp[GW_DIAG_MAX_PACKET];
static uint16_t next_seq = 100;

/* Send a request; returns response length, response in resp[] */
static size_t req(const struct gw_diag_peer *p, uint8_t type, const uint8_t *pl, uint16_t len)
{
	uint8_t buf[GW_DIAG_MAX_PACKET];
	size_t n = gw_diag_write_hdr(buf, sizeof(buf), type, next_seq, len);

	memcpy(&buf[n], pl, len);
	memset(resp, 0xEE, sizeof(resp));
	return gw_diag_handle(buf, n + len, p, resp, sizeof(resp));
}

static void assert_resp(size_t n, uint8_t type, uint16_t payload_len)
{
	zassert_equal(n, GW_DIAG_HDR_LEN + payload_len, "length %zu", n);
	zassert_equal(sys_get_be16(&resp[0]), GW_DIAG_MAGIC);
	zassert_equal(resp[3], type | GW_DIAG_RESP_BIT, "type 0x%02x", resp[3]);
	zassert_equal(sys_get_be16(&resp[4]), next_seq, "seq echoed");
	zassert_equal(sys_get_be16(&resp[6]), payload_len);
}

static void assert_nack(size_t n, uint8_t type, enum gw_diag_err err)
{
	zassert_equal(n, GW_DIAG_HDR_LEN + 2);
	zassert_equal(resp[3], GW_DIAG_NACK);
	zassert_equal(resp[8], type);
	zassert_equal(resp[9], err, "err 0x%02x", resp[9]);
}

static size_t frame_req(uint8_t type, uint8_t iface, uint32_t id, uint8_t flags, uint8_t len)
{
	uint8_t body[16];
	struct gw_frame f = {.id = id,
			     .len = len,
			     .flags = flags,
			     .data = {0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7}};
	size_t n = gw_diag_encode_frame_body(body, sizeof(body), iface, &f);

	return req(&tester, type, body, (uint16_t)n);
}

ZTEST_SUITE(diag_handler, NULL, NULL, h_reset, NULL, NULL);

ZTEST(diag_handler, test_ping)
{
	size_t n = req(&tester, GW_DIAG_PING, NULL, 0);

	assert_resp(n, GW_DIAG_PING, 8);
	zassert_equal(resp[12], 0, "fw major");
	zassert_equal(resp[13], 1, "fw minor");
	zassert_equal(resp[15], GW_DIAG_VERSION);
	zassert_equal(gw_stats_get(GW_STAT_DIAG_RX), 1);
	zassert_equal(gw_stats_get(GW_STAT_DIAG_TX), 1);
}

ZTEST(diag_handler, test_status_reflects_bus_off)
{
	size_t n = req(&tester, GW_DIAG_GET_STATUS, NULL, 0);

	assert_resp(n, GW_DIAG_GET_STATUS, 32);
	zassert_equal(resp[8], GW_SYS_RUNNING);
	zassert_equal(resp[9], 1, "can0 error-active");
	zassert_equal(resp[11], GW_ETH_NOT_PRESENT, "no networking in this build");
	zassert_equal(sys_get_be32(&resp[12]), 0, "no active faults");
	zassert_equal(resp[37], 7, "route count from routes.yaml");

	h_set_state(GW_IF_CAN1, CAN_STATE_BUS_OFF);
	gw_health_poll();
	n = req(&tester, GW_DIAG_GET_STATUS, NULL, 0);
	zassert_equal(resp[8], GW_SYS_DEGRADED);
	zassert_equal(resp[10], 4, "can1 bus-off");
	zassert_equal(sys_get_be32(&resp[12]), BIT(GW_FAULT_CAN_BUS_OFF));
	zassert_equal(sys_get_be16(&resp[20]), GW_FAULT_CAN_BUS_OFF, "last fault code");
	zassert_equal(sys_get_be32(&resp[24]), GW_IF_CAN1, "last fault detail");
}

ZTEST(diag_handler, test_stats_and_reset)
{
	static const uint8_t d[8];

	h_inject(GW_IF_CAN0, 0x100, 0, 8, d);
	h_settle();
	size_t n = req(&tester, GW_DIAG_GET_STATS, NULL, 0);

	assert_resp(n, GW_DIAG_GET_STATS, 4 + 4 * GW_STAT_COUNT);
	zassert_equal(resp[8], GW_STAT_COUNT);
	zassert_equal(sys_get_be32(&resp[12 + 4 * GW_STAT_CAN0_RX]), 1);
	zassert_equal(sys_get_be32(&resp[12 + 4 * GW_STAT_CAN1_TX_OK]), 1);

	n = req(&tester, GW_DIAG_RESET_STATS, NULL, 0);
	assert_resp(n, GW_DIAG_RESET_STATS, 0);
	zassert_equal(gw_stats_get(GW_STAT_CAN0_RX), 0);
}

ZTEST(diag_handler, test_route_stats_paging)
{
	static const uint8_t d[8];
	uint8_t start = 0;

	h_inject(GW_IF_CAN0, 0x101, 0, 4, d); /* rule 1 */
	h_settle();
	size_t n = req(&tester, GW_DIAG_GET_ROUTE_STATS, &start, 1);

	assert_resp(n, GW_DIAG_GET_ROUTE_STATS, 4 + 4 * 7);
	zassert_equal(resp[8], 7, "total");
	zassert_equal(resp[10], 7, "count");
	zassert_equal(sys_get_be32(&resp[12 + 4]), 1, "rule 1 hit once");

	start = 5;
	n = req(&tester, GW_DIAG_GET_ROUTE_STATS, &start, 1);
	assert_resp(n, GW_DIAG_GET_ROUTE_STATS, 4 + 4 * 2);
	start = 200;
	n = req(&tester, GW_DIAG_GET_ROUTE_STATS, &start, 1);
	assert_resp(n, GW_DIAG_GET_ROUTE_STATS, 4);
	n = req(&tester, GW_DIAG_GET_ROUTE_STATS, NULL, 0);
	assert_nack(n, GW_DIAG_GET_ROUTE_STATS, GW_DIAG_E_BAD_PAYLOAD);
}

ZTEST(diag_handler, test_faults_list)
{
	gw_fault_report(GW_FAULT_INVALID_FRAME, 0);
	size_t n = req(&tester, GW_DIAG_GET_FAULTS, NULL, 0);

	assert_resp(n, GW_DIAG_GET_FAULTS, 4 + 4 * GW_FAULT_COUNT);
	zassert_equal(sys_get_be32(&resp[12 + 4 * GW_FAULT_INVALID_FRAME]), 1);
}

ZTEST(diag_handler, test_malformed_requests)
{
	uint8_t junk[3] = {1, 2, 3};
	uint8_t bad[8];

	/* too short / wrong magic: silently dropped, counted */
	zassert_equal(gw_diag_handle(junk, sizeof(junk), &tester, resp, sizeof(resp)), 0);
	memset(bad, 0, sizeof(bad));
	zassert_equal(gw_diag_handle(bad, sizeof(bad), &tester, resp, sizeof(resp)), 0);
	zassert_equal(gw_stats_get(GW_STAT_DIAG_INVALID), 2);
	zassert_equal(gw_stats_get(GW_STAT_DIAG_TX), 0);

	/* unknown type, payload on a no-payload request, response type as request */
	assert_nack(req(&tester, 0x55, NULL, 0), 0x55, GW_DIAG_E_UNKNOWN_TYPE);
	assert_nack(req(&tester, GW_DIAG_PING, junk, 3), GW_DIAG_PING, GW_DIAG_E_BAD_PAYLOAD);
	assert_nack(req(&tester, 0x81, NULL, 0), 0x81, GW_DIAG_E_UNKNOWN_TYPE);
	assert_nack(req(&tester, GW_DIAG_STREAM_FRAME, NULL, 0), GW_DIAG_STREAM_FRAME,
		    GW_DIAG_E_UNKNOWN_TYPE);
	zassert_equal(gw_stats_get(GW_STAT_DIAG_NACK), 4);
	zassert_equal(gw_fault_count(GW_FAULT_INVALID_DIAG_PACKET), 6);
}

ZTEST(diag_handler, test_repeated_requests)
{
	for (int i = 0; i < 1000; i++) {
		next_seq = (uint16_t)i;
		assert_resp(req(&tester, GW_DIAG_GET_STATUS, NULL, 0), GW_DIAG_GET_STATUS, 32);
	}
	zassert_equal(gw_stats_get(GW_STAT_DIAG_RX), 1000);
	zassert_equal(gw_stats_get(GW_STAT_DIAG_TX), 1000);
	next_seq = 100;
}

ZTEST(diag_handler, test_subscription_exclusive_and_lease)
{
	size_t n = req(&tester, GW_DIAG_SUBSCRIBE, NULL, 0);

	assert_resp(n, GW_DIAG_SUBSCRIBE, 4);
	zassert_equal(sys_get_be32(&resp[8]), CONFIG_GW_DIAG_SUB_LEASE_MS);
	zassert_true(gw_diag_stream_active());

	assert_nack(req(&other, GW_DIAG_SUBSCRIBE, NULL, 0), GW_DIAG_SUBSCRIBE, GW_DIAG_E_BUSY);
	assert_resp(req(&tester, GW_DIAG_SUBSCRIBE, NULL, 0), GW_DIAG_SUBSCRIBE, 4); /* renew */

	/* other peer's unsubscribe must not cancel tester's subscription */
	(void)req(&other, GW_DIAG_UNSUBSCRIBE, NULL, 0);
	zassert_true(gw_diag_stream_active());

	/* lease expiry */
	gw_diag_lease_check(k_uptime_get_32() + CONFIG_GW_DIAG_SUB_LEASE_MS + 1);
	zassert_false(gw_diag_stream_active());
	zassert_equal(gw_fault_count(GW_FAULT_DIAG_LEASE_TIMEOUT), 1);

	/* after expiry another tester may subscribe */
	assert_resp(req(&other, GW_DIAG_SUBSCRIBE, NULL, 0), GW_DIAG_SUBSCRIBE, 4);
	assert_resp(req(&other, GW_DIAG_UNSUBSCRIBE, NULL, 0), GW_DIAG_UNSUBSCRIBE, 0);
	zassert_false(gw_diag_stream_active());
}

ZTEST(diag_handler, test_lease_not_expired_early)
{
	(void)req(&tester, GW_DIAG_SUBSCRIBE, NULL, 0);
	gw_diag_lease_check(k_uptime_get_32() + CONFIG_GW_DIAG_SUB_LEASE_MS - 100);
	zassert_true(gw_diag_stream_active());
}

ZTEST(diag_handler, test_can_send_allowed)
{
	size_t n = frame_req(GW_DIAG_CAN_SEND, GW_IF_CAN1, 0x301, 0, 3);

	assert_resp(n, GW_DIAG_CAN_SEND, 0);
	h_settle();
	zassert_equal(h_sent_count(), 1);
	zassert_equal(h_sent_at(0)->ch, GW_IF_CAN1);
	zassert_equal(h_sent_at(0)->frame.id, 0x301);
	zassert_equal(h_sent_at(0)->frame.data[2], 0xA2);
	zassert_equal(gw_stats_get(GW_STAT_ETH_CAN_SEND_OK), 1);
}

ZTEST(diag_handler, test_can_send_denied)
{
	assert_nack(frame_req(GW_DIAG_CAN_SEND, GW_IF_CAN0, 0x301, 0, 3), GW_DIAG_CAN_SEND,
		    GW_DIAG_E_ROUTE_DENIED);
	assert_nack(frame_req(GW_DIAG_CAN_SEND, GW_IF_CAN1, 0x100, 0, 8), GW_DIAG_CAN_SEND,
		    GW_DIAG_E_ROUTE_DENIED);
	assert_nack(frame_req(GW_DIAG_CAN_SEND, GW_IF_CAN1, 0x800, 0, 1), GW_DIAG_CAN_SEND,
		    GW_DIAG_E_INVALID_FRAME);
	assert_nack(frame_req(GW_DIAG_CAN_SEND, GW_IF_CAN1, 0x301, 0x80, 1), GW_DIAG_CAN_SEND,
		    GW_DIAG_E_INVALID_FRAME);
	assert_nack(req(&tester, GW_DIAG_CAN_SEND, (const uint8_t *)"abc", 3), GW_DIAG_CAN_SEND,
		    GW_DIAG_E_BAD_PAYLOAD);
	h_settle();
	zassert_equal(h_sent_count(), 0);
	zassert_equal(gw_stats_get(GW_STAT_ETH_CAN_SEND_DENIED), 4);
}

ZTEST(diag_handler, test_can_send_queue_full)
{
	/* cooperative test thread: TX thread cannot drain between requests;
	 * the first frame goes straight to the blocked TX thread.
	 */
	for (int i = 0; i < CONFIG_GW_CAN_TX_QUEUE_LEN + 1; i++) {
		assert_resp(frame_req(GW_DIAG_CAN_SEND, GW_IF_CAN1, 0x300, 0, 1), GW_DIAG_CAN_SEND,
			    0);
	}
	assert_nack(frame_req(GW_DIAG_CAN_SEND, GW_IF_CAN1, 0x300, 0, 1), GW_DIAG_CAN_SEND,
		    GW_DIAG_E_QUEUE_FULL);
	h_settle();
	zassert_equal(h_sent_count(), CONFIG_GW_CAN_TX_QUEUE_LEN + 1);
}

ZTEST(diag_handler, test_can_send_to_bus_off_channel)
{
	h_set_state(GW_IF_CAN1, CAN_STATE_BUS_OFF);
	assert_nack(frame_req(GW_DIAG_CAN_SEND, GW_IF_CAN1, 0x300, 0, 1), GW_DIAG_CAN_SEND,
		    GW_DIAG_E_NOT_READY);
}

ZTEST(diag_handler, test_sim_inject_not_built)
{
	/* SIM_INJECT_CAN is not enabled in this build: must be unknown */
	assert_nack(frame_req(GW_DIAG_SIM_INJECT_CAN, GW_IF_CAN0, 0x100, 0, 8),
		    GW_DIAG_SIM_INJECT_CAN, GW_DIAG_E_UNKNOWN_TYPE);
}
