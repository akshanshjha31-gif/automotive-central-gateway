/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <zephyr/drivers/can/can_fake.h>
#include <zephyr/fff.h>
#include <zephyr/ztest.h>

#include <gw/gw_app.h>
#include <gw/gw_can.h>
#include <gw/gw_diag.h>
#include <gw/gw_fault.h>
#include <gw/gw_health.h>
#include <gw/gw_stats.h>

#include "harness.h"

DEFINE_FFF_GLOBALS;

static const struct device *const devs[GW_CAN_CHANNEL_COUNT] = {
	DEVICE_DT_GET(DT_NODELABEL(fake_can0)),
	DEVICE_DT_GET(DT_NODELABEL(fake_can1)),
};

struct h_chan {
	can_rx_callback_t rx_cb[2]; /* [0] standard, [1] extended */
	void *rx_data[2];
	can_state_change_callback_t state_cb;
	void *state_data;
	enum can_state state;
};

static struct h_chan chans[GW_CAN_CHANNEL_COUNT];
static struct h_sent sent[H_MAX_SENT];
static atomic_t sent_n;
static volatile enum h_send_mode send_mode;
static volatile int send_err;
static bool initialised;

static int dev_index(const struct device *dev)
{
	for (int i = 0; i < GW_CAN_CHANNEL_COUNT; i++) {
		if (devs[i] == dev) {
			return i;
		}
	}
	zassert_unreachable("unknown device %p", dev);
	return -1;
}

static int fake_add_rx_filter(const struct device *dev, can_rx_callback_t cb, void *data,
			      const struct can_filter *filter)
{
	int i = dev_index(dev);
	int slot = (filter->flags & CAN_FILTER_IDE) ? 1 : 0;

	chans[i].rx_cb[slot] = cb;
	chans[i].rx_data[slot] = data;
	return slot;
}

static void fake_set_state_cb(const struct device *dev, can_state_change_callback_t cb,
			      void *data)
{
	int i = dev_index(dev);

	chans[i].state_cb = cb;
	chans[i].state_data = data;
}

static int fake_get_state(const struct device *dev, enum can_state *state,
			  struct can_bus_err_cnt *err_cnt)
{
	if (state != NULL) {
		*state = chans[dev_index(dev)].state;
	}
	if (err_cnt != NULL) {
		*err_cnt = (struct can_bus_err_cnt){0};
	}
	return 0;
}

static int fake_send(const struct device *dev, const struct can_frame *frame,
		     k_timeout_t timeout, can_tx_callback_t cb, void *data)
{
	ARG_UNUSED(timeout);

	if (send_mode == H_SEND_RETURN_ERROR) {
		return send_err;
	}
	atomic_val_t n = atomic_inc(&sent_n);

	if (n < H_MAX_SENT) {
		sent[n].ch = (unsigned int)dev_index(dev);
		sent[n].frame = *frame;
	}
	if (cb != NULL) {
		cb(dev, send_mode == H_SEND_CB_ERROR ? send_err : 0, data);
	}
	return 0;
}

/* The fake CAN driver registers a ztest rule that resets every fake
 * (including custom_fake) before each test, so delegates are re-installed
 * from the per-test setup.
 */
static void install_delegates(void)
{
	fake_can_add_rx_filter_fake.custom_fake = fake_add_rx_filter;
	fake_can_set_state_change_callback_fake.custom_fake = fake_set_state_cb;
	fake_can_get_state_fake.custom_fake = fake_get_state;
	fake_can_send_fake.custom_fake = fake_send;
}

void h_init_once(void)
{
	install_delegates();
	if (initialised) {
		return;
	}
	for (int i = 0; i < GW_CAN_CHANNEL_COUNT; i++) {
		chans[i].state = CAN_STATE_ERROR_ACTIVE;
	}

	zassert_ok(gw_app_init(&gw_routes_default), "production table must start");
	zassert_equal(fake_can_start_fake.call_count, GW_CAN_CHANNEL_COUNT);
	for (int i = 0; i < GW_CAN_CHANNEL_COUNT; i++) {
		zassert_not_null(chans[i].rx_cb[0], "std filter on ch %d", i);
		zassert_not_null(chans[i].rx_cb[1], "ext filter on ch %d", i);
		zassert_not_null(chans[i].state_cb, "state callback on ch %d", i);
	}
	initialised = true;
}

void h_settle(void)
{
	k_sleep(K_MSEC(20));
}

void h_reset(void *fixture)
{
	ARG_UNUSED(fixture);
	h_init_once();
	h_settle();
	for (int i = 0; i < GW_CAN_CHANNEL_COUNT; i++) {
		h_set_state(i, CAN_STATE_ERROR_ACTIVE);
	}
	send_mode = H_SEND_OK;
	send_err = 0;
	gw_diag_stream_reset();
	gw_health_poll();
	gw_stats_reset();
	gw_fault_reset_counters();
	for (int i = 1; i < GW_FAULT_COUNT; i++) {
		(void)gw_fault_clear_active((enum gw_fault)i);
	}
	atomic_clear(&sent_n);
}

void h_inject(unsigned int ch, uint32_t id, uint8_t flags, uint8_t dlc, const uint8_t *data)
{
	struct can_frame f = {.id = id, .flags = flags, .dlc = dlc};
	int slot = (flags & CAN_FRAME_IDE) ? 1 : 0;

	if (data != NULL) {
		memcpy(f.data, data, MIN(dlc, sizeof(f.data)));
	}
	chans[ch].rx_cb[slot](devs[ch], &f, chans[ch].rx_data[slot]);
}

void h_set_state(unsigned int ch, enum can_state st)
{
	chans[ch].state = st;
	if (chans[ch].state_cb != NULL) {
		chans[ch].state_cb(devs[ch], st, (struct can_bus_err_cnt){0}, chans[ch].state_data);
	}
}

void h_set_state_silent(unsigned int ch, enum can_state st)
{
	chans[ch].state = st;
}

void h_set_send_mode(enum h_send_mode mode, int err)
{
	send_err = err;
	send_mode = mode;
}

uint32_t h_sent_count(void)
{
	return MIN((uint32_t)atomic_get(&sent_n), H_MAX_SENT);
}

uint32_t h_sent_count_on(unsigned int ch)
{
	uint32_t n = 0;

	for (uint32_t i = 0; i < h_sent_count(); i++) {
		n += (sent[i].ch == ch) ? 1U : 0U;
	}
	return n;
}

const struct h_sent *h_sent_at(uint32_t i)
{
	return i < h_sent_count() ? &sent[i] : NULL;
}
