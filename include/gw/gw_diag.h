/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Diagnostic service: request handler (transport independent), stream
 * subscription management, and the UDP transport.
 */

#ifndef GW_DIAG_H_
#define GW_DIAG_H_

#include <zephyr/kernel.h>
#include <gw/gw_types.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Transport-independent identity of a diagnostic client. */
struct gw_diag_peer {
	uint8_t family; /**< 0 = invalid/none, 4 = IPv4 */
	uint8_t addr[4];
	uint16_t port;  /**< host byte order */
};

/**
 * Handle one request datagram and produce the response.
 * Pure function of (request, peer, gateway state): no I/O.
 *
 * @return response length in @p resp (0 = send nothing).
 */
size_t gw_diag_handle(const uint8_t *req, size_t n, const struct gw_diag_peer *peer,
		      uint8_t *resp, size_t cap);

/* ---- Stream subscription (CAN -> Ethernet forwarding) ---- */

/** True if a subscriber is registered (cheap, lock-free). */
bool gw_diag_stream_active(void);

/** Copy of the current subscriber. @return false if none. */
bool gw_diag_stream_peer(struct gw_diag_peer *out);

/**
 * Queue a frame for the subscriber. Never blocks.
 * @retval 0 queued, -ENOTCONN no subscriber, -ENOBUFS queue full
 */
int gw_diag_stream_enqueue(const struct gw_frame *f);

/** Take the next frame to stream (used by the UDP stream thread). */
int gw_diag_stream_dequeue(struct gw_frame *f, k_timeout_t timeout);

/** Expire the subscription if its lease ran out. Called by health. */
void gw_diag_lease_check(uint32_t now_ms);

/** Remove any subscription and flush the stream queue. */
void gw_diag_stream_reset(void);

/* ---- UDP transport ---- */

/** Start the UDP server and stream threads (CONFIG_GW_DIAG_UDP only). */
int gw_diag_udp_start(void);

/** True while the UDP server socket is bound and receiving. */
bool gw_diag_udp_ready(void);

#ifdef __cplusplus
}
#endif

#endif /* GW_DIAG_H_ */
