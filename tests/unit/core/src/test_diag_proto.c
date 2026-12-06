/*
 * SPDX-License-Identifier: Apache-2.0
 * Unit tests: diagnostic protocol encoding/decoding (REQ-DIAG-02, REQ-DIAG-03).
 */

#include <string.h>
#include <zephyr/ztest.h>
#include <gw/gw_diag_proto.h>

static size_t make_req(uint8_t *buf, uint8_t type, uint16_t seq, const uint8_t *pl, uint16_t len)
{
	size_t n = gw_diag_write_hdr(buf, GW_DIAG_MAX_PACKET, type, seq, len);

	memcpy(&buf[n], pl, len);
	return n + len;
}

ZTEST_SUITE(gw_diag_proto, NULL, NULL, NULL, NULL, NULL);

ZTEST(gw_diag_proto, test_header_layout_big_endian)
{
	uint8_t buf[8];

	zassert_equal(gw_diag_write_hdr(buf, sizeof(buf), 0x02, 0x1234, 0x0102), 8);
	const uint8_t expect[8] = {0x47, 0x57, 0x01, 0x02, 0x12, 0x34, 0x01, 0x02};

	zassert_mem_equal(buf, expect, 8);
	zassert_equal(gw_diag_write_hdr(buf, 7, 0x02, 0, 0), 0, "cap too small");
}

ZTEST(gw_diag_proto, test_parse_valid)
{
	uint8_t buf[32];
	const uint8_t pl[3] = {1, 2, 3};
	size_t n = make_req(buf, GW_DIAG_PING, 77, pl, 3);
	struct gw_diag_hdr h;
	const uint8_t *p;

	zassert_equal(gw_diag_parse(buf, n, &h, &p), GW_DIAG_E_OK);
	zassert_equal(h.type, GW_DIAG_PING);
	zassert_equal(h.seq, 77);
	zassert_equal(h.len, 3);
	zassert_equal(p, &buf[8]);
}

ZTEST(gw_diag_proto, test_parse_too_short_and_bad_magic_dropped)
{
	uint8_t buf[16] = {0x47, 0x57, 0x01, 0x01, 0, 0, 0, 0};
	struct gw_diag_hdr h;
	const uint8_t *p;

	zassert_equal(gw_diag_parse(buf, 7, &h, &p), GW_DIAG_E_DROP);
	zassert_equal(gw_diag_parse(NULL, 8, &h, &p), GW_DIAG_E_DROP);
	buf[0] = 0x00;
	zassert_equal(gw_diag_parse(buf, 8, &h, &p), GW_DIAG_E_DROP);
}

ZTEST(gw_diag_proto, test_parse_bad_version)
{
	uint8_t buf[8];
	struct gw_diag_hdr h;
	const uint8_t *p;

	(void)gw_diag_write_hdr(buf, 8, GW_DIAG_PING, 5, 0);
	buf[2] = 0x02;
	zassert_equal(gw_diag_parse(buf, 8, &h, &p), GW_DIAG_E_BAD_VERSION);
	zassert_equal(h.seq, 5, "seq still available for the NACK");
}

ZTEST(gw_diag_proto, test_parse_length_mismatch)
{
	uint8_t buf[16];
	struct gw_diag_hdr h;
	const uint8_t *p;

	(void)gw_diag_write_hdr(buf, sizeof(buf), GW_DIAG_PING, 1, 4);
	zassert_equal(gw_diag_parse(buf, 8 + 3, &h, &p), GW_DIAG_E_BAD_LENGTH, "short");
	zassert_equal(gw_diag_parse(buf, 8 + 5, &h, &p), GW_DIAG_E_BAD_LENGTH, "long");
	zassert_equal(gw_diag_parse(buf, 8 + 4, &h, &p), GW_DIAG_E_OK);
}

ZTEST(gw_diag_proto, test_parse_oversized)
{
	static uint8_t buf[GW_DIAG_MAX_PACKET + 1];
	struct gw_diag_hdr h;
	const uint8_t *p;

	(void)gw_diag_write_hdr(buf, sizeof(buf), GW_DIAG_PING, 1, GW_DIAG_MAX_PAYLOAD + 1);
	zassert_equal(gw_diag_parse(buf, sizeof(buf), &h, &p), GW_DIAG_E_BAD_LENGTH);
}

ZTEST(gw_diag_proto, test_nack_encoding)
{
	uint8_t buf[16];

	zassert_equal(gw_diag_encode_nack(buf, sizeof(buf), 9, 0x33, GW_DIAG_E_UNKNOWN_TYPE), 10);
	zassert_equal(buf[3], GW_DIAG_NACK);
	zassert_equal(buf[8], 0x33);
	zassert_equal(buf[9], GW_DIAG_E_UNKNOWN_TYPE);
	zassert_equal(gw_diag_encode_nack(buf, 9, 9, 0x33, GW_DIAG_E_BAD_LENGTH), 0);
}

ZTEST(gw_diag_proto, test_frame_body_roundtrip)
{
	struct gw_frame in = {.id = 0x18FEF1AB,
			      .len = 5,
			      .flags = GW_FRAME_EXT,
			      .src_if = GW_IF_CAN1,
			      .data = {1, 2, 3, 4, 5}};
	struct gw_frame out;
	uint8_t buf[16];
	uint8_t iface;
	size_t n = gw_diag_encode_frame_body(buf, sizeof(buf), GW_IF_CAN1, &in);

	zassert_equal(n, 13);
	zassert_equal(buf[4], 0x18, "id big-endian");
	zassert_equal(buf[7], 0xAB);
	zassert_equal(gw_diag_decode_frame_body(buf, n, &iface, &out), GW_DIAG_E_OK);
	zassert_equal(iface, GW_IF_CAN1);
	zassert_equal(out.id, in.id);
	zassert_equal(out.len, 5);
	zassert_equal(out.flags, GW_FRAME_EXT);
	zassert_equal(out.src_if, GW_IF_ETH, "decoded frames originate from Ethernet");
	zassert_mem_equal(out.data, in.data, 5);
}

ZTEST(gw_diag_proto, test_frame_body_rejects_bad_payloads)
{
	uint8_t buf[17] = {GW_IF_CAN0, 0, 2, 0, 0, 0, 0x01, 0x23, 0xAA, 0xBB};
	struct gw_frame out;
	uint8_t iface;

	zassert_equal(gw_diag_decode_frame_body(buf, 10, &iface, &out), GW_DIAG_E_OK);
	zassert_equal(gw_diag_decode_frame_body(buf, 7, &iface, &out), GW_DIAG_E_BAD_PAYLOAD,
		      "shorter than fixed part");
	zassert_equal(gw_diag_decode_frame_body(buf, 11, &iface, &out), GW_DIAG_E_BAD_PAYLOAD,
		      "trailing byte");
	zassert_equal(gw_diag_decode_frame_body(buf, 9, &iface, &out), GW_DIAG_E_BAD_PAYLOAD,
		      "missing data byte");
	buf[2] = 9;
	zassert_equal(gw_diag_decode_frame_body(buf, 17, &iface, &out), GW_DIAG_E_BAD_PAYLOAD,
		      "len > 8");
	buf[2] = 2;
	buf[3] = 1;
	zassert_equal(gw_diag_decode_frame_body(buf, 10, &iface, &out), GW_DIAG_E_BAD_PAYLOAD,
		      "reserved byte not zero");
}

ZTEST(gw_diag_proto, test_stream_encoding)
{
	struct gw_frame f = {
		.id = 0x100, .len = 8, .src_if = GW_IF_CAN0, .data = {1, 2, 3, 4, 5, 6, 7, 8}};
	uint8_t buf[32];
	struct gw_diag_hdr h;
	const uint8_t *p;
	size_t n = gw_diag_encode_stream(buf, sizeof(buf), 3, 0x01020304, &f);

	zassert_equal(n, 8 + 4 + 8 + 8);
	zassert_equal(gw_diag_parse(buf, n, &h, &p), GW_DIAG_E_OK);
	zassert_equal(h.type, GW_DIAG_STREAM_FRAME);
	zassert_equal(p[0], 0x01);
	zassert_equal(p[4], GW_IF_CAN0, "iface = source interface");
	zassert_equal(gw_diag_encode_stream(buf, 20, 3, 0, &f), 0, "cap too small");
}
