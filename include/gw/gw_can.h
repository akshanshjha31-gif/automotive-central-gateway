/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * CAN interface layer (Zephyr CAN driver API).
 *
 * Logical channel n is bound to the devicetree alias "gw-can<n>".
 * RX: the driver RX callback (ISR context) converts the frame and hands it
 *     to gw_router_submit() without blocking.
 * TX: one bounded queue and one thread per channel; can_send() is called
 *     with a bounded timeout and a completion callback.
 */

#ifndef GW_CAN_H_
#define GW_CAN_H_

#include <zephyr/drivers/can.h>
#include <gw/gw_types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Channel states. Values are part of the diagnostic protocol. */
enum gw_can_ch_state {
	GW_CH_DOWN = 0,          /**< not initialised / init failed */
	GW_CH_ERROR_ACTIVE = 1,
	GW_CH_ERROR_WARNING = 2,
	GW_CH_ERROR_PASSIVE = 3,
	GW_CH_BUS_OFF = 4,
	GW_CH_STOPPED = 5,
};

/**
 * Initialise all channels: check device readiness, install accept-all RX
 * filters (standard and extended), register the state-change callback,
 * start the controller and the TX threads.
 * A channel that fails is left in GW_CH_DOWN and fault CAN_INIT is set;
 * other channels continue to operate.
 *
 * @return number of channels successfully started.
 */
int gw_can_init(void);

/**
 * Enqueue a frame for transmission on channel @p ch. Never blocks.
 * Frames are rejected (and counted) if the queue is full or the channel is
 * down or bus-off.
 *
 * @retval 0 queued
 * @retval -EINVAL bad channel
 * @retval -ENETDOWN channel not operational
 * @retval -ENOBUFS TX queue full
 */
int gw_can_tx_enqueue(unsigned int ch, const struct gw_frame *f);

enum gw_can_ch_state gw_can_channel_state(unsigned int ch);

/** Convert a Zephyr CAN frame received on @p ch into a gateway frame. */
enum gw_status gw_can_from_zephyr(const struct can_frame *in, unsigned int ch,
				  struct gw_frame *out);

/** Convert a validated gateway frame into a Zephyr CAN frame. */
void gw_can_to_zephyr(const struct gw_frame *in, struct can_frame *out);

/**
 * Same path as the driver RX callback (conversion, counters, submission to
 * the router). Used by the native_sim SIM_INJECT_CAN diagnostic request.
 */
void gw_can_rx_frame(unsigned int ch, const struct can_frame *frame);

/** Device bound to channel @p ch (NULL if none). For tests and diagnostics. */
const struct device *gw_can_device(unsigned int ch);

#ifdef __cplusplus
}
#endif

#endif /* GW_CAN_H_ */
