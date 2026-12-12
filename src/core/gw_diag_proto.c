/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <zephyr/sys/byteorder.h>
#include <gw/gw_diag_proto.h>

enum gw_diag_err gw_diag_parse(const uint8_t *buf, size_t n, struct gw_diag_hdr *hdr,
			       const uint8_t **payload)
{
	if (buf == NULL || n < GW_DIAG_HDR_LEN) {
		return GW_DIAG_E_DROP;
	}
	hdr->magic = sys_get_be16(&buf[0]);
	if (hdr->magic != GW_DIAG_MAGIC) {
		return GW_DIAG_E_DROP;
	}
	hdr->version = buf[2];
	hdr->type = buf[3];
	hdr->seq = sys_get_be16(&buf[4]);
	hdr->len = sys_get_be16(&buf[6]);
	*payload = &buf[GW_DIAG_HDR_LEN];

	if (hdr->version != GW_DIAG_VERSION) {
		return GW_DIAG_E_BAD_VERSION;
	}
	if (n > GW_DIAG_MAX_PACKET || (size_t)hdr->len != n - GW_DIAG_HDR_LEN) {
		return GW_DIAG_E_BAD_LENGTH;
	}
	return GW_DIAG_E_OK;
}

size_t gw_diag_write_hdr(uint8_t *buf, size_t cap, uint8_t type, uint16_t seq, uint16_t payload_len)
{
	if (cap < GW_DIAG_HDR_LEN) {
		return 0;
	}
	sys_put_be16(GW_DIAG_MAGIC, &buf[0]);
	buf[2] = GW_DIAG_VERSION;
	buf[3] = type;
	sys_put_be16(seq, &buf[4]);
	sys_put_be16(payload_len, &buf[6]);
	return GW_DIAG_HDR_LEN;
}

size_t gw_diag_encode_nack(uint8_t *buf, size_t cap, uint16_t seq, uint8_t req_type,
			   enum gw_diag_err err)
{
	/* NACK payload: u8 rejected request type, u8 error code */
	const size_t nack_payload_len = 2U;

	if (cap < GW_DIAG_HDR_LEN + nack_payload_len) {
		return 0;
	}
	(void)gw_diag_write_hdr(buf, cap, GW_DIAG_NACK, seq, nack_payload_len);
	buf[GW_DIAG_HDR_LEN] = req_type;
	buf[GW_DIAG_HDR_LEN + 1U] = (uint8_t)err;
	return GW_DIAG_HDR_LEN + nack_payload_len;
}

enum gw_diag_err gw_diag_decode_frame_body(const uint8_t *p, size_t n, uint8_t *iface,
					   struct gw_frame *out)
{
	uint8_t len;

	if (n < GW_DIAG_FRAME_FIXED_LEN) {
		return GW_DIAG_E_BAD_PAYLOAD;
	}
	len = p[2];
	if (len > GW_CAN_MAX_LEN || n != GW_DIAG_FRAME_FIXED_LEN + len || p[3] != 0U) {
		return GW_DIAG_E_BAD_PAYLOAD;
	}
	*iface = p[0];
	memset(out, 0, sizeof(*out));
	out->flags = p[1];
	out->len = len;
	out->id = sys_get_be32(&p[4]);
	out->src_if = GW_IF_ETH;
	memcpy(out->data, &p[GW_DIAG_FRAME_FIXED_LEN], len);
	return GW_DIAG_E_OK;
}

size_t gw_diag_encode_frame_body(uint8_t *p, size_t cap, uint8_t iface, const struct gw_frame *f)
{
	size_t need;

	if (f->len > GW_CAN_MAX_LEN) {
		return 0;
	}
	need = GW_DIAG_FRAME_FIXED_LEN + f->len;
	if (cap < need) {
		return 0;
	}
	p[0] = iface;
	p[1] = f->flags;
	p[2] = f->len;
	p[3] = 0U;
	sys_put_be32(f->id, &p[4]);
	memcpy(&p[GW_DIAG_FRAME_FIXED_LEN], f->data, f->len);
	return need;
}

size_t gw_diag_encode_stream(uint8_t *buf, size_t cap, uint16_t seq, uint32_t ts_ms,
			     const struct gw_frame *f)
{
	const size_t body_off = GW_DIAG_HDR_LEN + GW_DIAG_STREAM_TS_LEN;
	size_t body_len;

	if (cap < body_off) {
		return 0;
	}
	body_len = gw_diag_encode_frame_body(&buf[body_off], cap - body_off, f->src_if, f);
	if (body_len == 0U) {
		return 0;
	}
	sys_put_be32(ts_ms, &buf[GW_DIAG_HDR_LEN]);
	(void)gw_diag_write_hdr(buf, cap, GW_DIAG_STREAM_FRAME, seq,
				(uint16_t)(GW_DIAG_STREAM_TS_LEN + body_len));
	return body_off + body_len;
}
