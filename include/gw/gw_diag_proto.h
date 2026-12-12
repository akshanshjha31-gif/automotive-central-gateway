/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Gateway diagnostic protocol (application-specific, NOT UDS/DoIP).
 * Wire encoding / decoding only; hardware and socket independent.
 * See docs/diagnostic_protocol.md for the normative description.
 *
 * All multi-byte fields are big-endian (network byte order).
 *
 *   0      2        3      4      6       8
 *   +------+--------+------+------+-------+----------------+
 *   |magic |version | type | seq  |  len  | payload (len)  |
 *   +------+--------+------+------+-------+----------------+
 *    0x4757   0x01
 */

#ifndef GW_DIAG_PROTO_H_
#define GW_DIAG_PROTO_H_

#include <gw/gw_types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GW_DIAG_MAGIC       0x4757U /* "GW" */
#define GW_DIAG_VERSION     0x01U
#define GW_DIAG_HDR_LEN     8U
#define GW_DIAG_MAX_PACKET  512U
#define GW_DIAG_MAX_PAYLOAD (GW_DIAG_MAX_PACKET - GW_DIAG_HDR_LEN)
#define GW_DIAG_RESP_BIT    0x80U

/** CAN frame payload (CAN_SEND / SIM_INJECT / STREAM body) fixed part. */
#define GW_DIAG_FRAME_FIXED_LEN 8U

/** STREAM_FRAME payload starts with a u32 timestamp, then the frame body. */
#define GW_DIAG_STREAM_TS_LEN 4U
#define GW_DIAG_STREAM_MAX_LEN                                                                     \
	(GW_DIAG_HDR_LEN + GW_DIAG_STREAM_TS_LEN + GW_DIAG_FRAME_FIXED_LEN + GW_CAN_MAX_LEN)

enum gw_diag_type {
	GW_DIAG_PING = 0x01,
	GW_DIAG_GET_STATUS = 0x02,
	GW_DIAG_GET_STATS = 0x03,
	GW_DIAG_GET_FAULTS = 0x04,
	GW_DIAG_RESET_STATS = 0x05,
	GW_DIAG_GET_ROUTE_STATS = 0x06,
	GW_DIAG_SUBSCRIBE = 0x10,
	GW_DIAG_UNSUBSCRIBE = 0x11,
	GW_DIAG_CAN_SEND = 0x20,
	GW_DIAG_STREAM_FRAME = 0x40,   /* unsolicited, gateway -> subscriber */
	GW_DIAG_SIM_INJECT_CAN = 0x70, /* native_sim test builds only */
	GW_DIAG_NACK = 0x7F,
};

enum gw_diag_err {
	GW_DIAG_E_OK = 0x00,
	GW_DIAG_E_BAD_VERSION = 0x01,
	GW_DIAG_E_BAD_LENGTH = 0x02,
	GW_DIAG_E_UNKNOWN_TYPE = 0x03,
	GW_DIAG_E_BAD_PAYLOAD = 0x04,
	GW_DIAG_E_ROUTE_DENIED = 0x05,
	GW_DIAG_E_BUSY = 0x06,
	GW_DIAG_E_QUEUE_FULL = 0x07,
	GW_DIAG_E_NOT_READY = 0x08,
	GW_DIAG_E_INVALID_FRAME = 0x09,
	/** Internal only: packet is not ours (too short / wrong magic). No reply. */
	GW_DIAG_E_DROP = 0xFF,
};

struct gw_diag_hdr {
	uint16_t magic;
	uint8_t version;
	uint8_t type;
	uint16_t seq;
	uint16_t len;
};

/**
 * Parse and validate a received datagram header.
 * Checks, in order: minimum size, magic (-> E_DROP, no reply), version,
 * declared length equals actual payload length.
 * On any result other than E_DROP, @p hdr is filled so a NACK can echo seq.
 */
enum gw_diag_err gw_diag_parse(const uint8_t *buf, size_t n, struct gw_diag_hdr *hdr,
			       const uint8_t **payload);

/** Write a header. @return GW_DIAG_HDR_LEN, or 0 if cap too small. */
size_t gw_diag_write_hdr(uint8_t *buf, size_t cap, uint8_t type, uint16_t seq,
			 uint16_t payload_len);

/** Encode a NACK packet. @return total length or 0 if cap too small. */
size_t gw_diag_encode_nack(uint8_t *buf, size_t cap, uint16_t seq, uint8_t req_type,
			   enum gw_diag_err err);

/**
 * Decode the frame body used by CAN_SEND and SIM_INJECT_CAN:
 *   u8 iface, u8 flags, u8 len, u8 reserved(0), u32 id, u8 data[len]
 * Payload length must be exactly 8 + len. The decoded frame has
 * src_if = GW_IF_ETH; @p iface receives the interface byte.
 */
enum gw_diag_err gw_diag_decode_frame_body(const uint8_t *p, size_t n, uint8_t *iface,
					   struct gw_frame *out);

/** Encode a frame body (same layout). @return bytes written or 0. */
size_t gw_diag_encode_frame_body(uint8_t *p, size_t cap, uint8_t iface, const struct gw_frame *f);

/**
 * Encode a complete STREAM_FRAME packet:
 *   payload = u32 timestamp_ms, frame body (iface = f->src_if)
 * @return total length or 0 if cap too small.
 */
size_t gw_diag_encode_stream(uint8_t *buf, size_t cap, uint16_t seq, uint32_t ts_ms,
			     const struct gw_frame *f);

#ifdef __cplusplus
}
#endif

#endif /* GW_DIAG_PROTO_H_ */
