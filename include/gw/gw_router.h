/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Routing engine runtime: central RX queue and routing thread.
 * Routing decisions use the hardware-independent gw_route module; delivery
 * goes through gw_can_tx_enqueue() and gw_diag_stream_enqueue().
 */

#ifndef GW_ROUTER_H_
#define GW_ROUTER_H_

#include <gw/gw_route.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Validate and install the routing table. Must be called before
 * gw_router_start(). On failure the table is NOT installed, fault
 * CFG_INVALID is set and the router refuses to start (no forwarding).
 */
enum gw_status gw_router_init(const struct gw_route_table *t);

/** Start the routing thread. @retval -EPERM if no valid table installed. */
int gw_router_start(void);

/** True once a valid table is installed. */
bool gw_router_ready(void);

/**
 * Submit a received frame for routing. ISR-safe, never blocks.
 * @retval 0 queued, -ENOBUFS queue full (frame dropped and counted)
 */
int gw_router_submit(const struct gw_frame *f);

/**
 * Route one frame synchronously in the caller's context (validation,
 * lookup, delivery to destination queues). The routing thread calls this;
 * tests may call it directly.
 */
void gw_router_process(const struct gw_frame *f);

/**
 * Ethernet-originated CAN transmission request (diagnostic CAN_SEND).
 * The frame (src_if must be GW_IF_ETH) must be valid, must match a FORWARD
 * rule whose dst_mask contains @p dst_if, and @p dst_if must be a CAN
 * channel. On success the frame is queued for transmission on dst_if only.
 *
 * @retval 0 queued
 * @retval -EINVAL invalid frame or destination
 * @retval -EACCES no rule permits this frame to this destination
 * @retval -ENOBUFS / -ENETDOWN from gw_can_tx_enqueue()
 * @retval -EPERM router not ready (invalid configuration)
 */
int gw_router_eth_to_can(const struct gw_frame *f, uint8_t dst_if);

const struct gw_route_table *gw_router_table(void);

#ifdef __cplusplus
}
#endif

#endif /* GW_ROUTER_H_ */
