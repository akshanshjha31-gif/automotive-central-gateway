/*
 * SPDX-License-Identifier: Apache-2.0
 * Test harness around two zephyr,fake-can controllers.
 */

#ifndef HARNESS_H_
#define HARNESS_H_

#include <zephyr/drivers/can.h>
#include <zephyr/kernel.h>
#include <gw/gw_types.h>

#define H_MAX_SENT 4096

enum h_send_mode {
	H_SEND_OK,            /* accept and complete with error 0 */
	H_SEND_CB_ERROR,      /* accept, complete with h_send_err via callback */
	H_SEND_RETURN_ERROR,  /* can_send() itself returns h_send_err */
};

struct h_sent {
	unsigned int ch;
	struct can_frame frame;
};

/** One-time bring-up through gw_app_init() with the production table. */
void h_init_once(void);

/** Reset counters, faults, fake behaviour and the sent-frame log. */
void h_reset(void *fixture);

/** Let gateway threads run until queues drain. */
void h_settle(void);

/** Deliver a frame via the RX callback captured from the driver (ISR path). */
void h_inject(unsigned int ch, uint32_t id, uint8_t flags, uint8_t dlc, const uint8_t *data);

/** Report a controller state change through the captured callback and
 * make subsequent can_get_state() return it.
 */
void h_set_state(unsigned int ch, enum can_state st);

/** Change what can_get_state() returns without invoking the callback. */
void h_set_state_silent(unsigned int ch, enum can_state st);

void h_set_send_mode(enum h_send_mode mode, int err);

uint32_t h_sent_count(void);
uint32_t h_sent_count_on(unsigned int ch);
const struct h_sent *h_sent_at(uint32_t i);

#endif /* HARNESS_H_ */
