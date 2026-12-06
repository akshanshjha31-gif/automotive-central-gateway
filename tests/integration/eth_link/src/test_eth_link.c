/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Integration: Ethernet interface loss and recovery (REQ-ETH-05,
 * REQ-FLT-01). The interface is taken administratively down with
 * net_if_down(); a physical cable pull on the target is NOT covered here.
 */

#include <zephyr/drivers/can/can_fake.h>
#include <zephyr/fff.h>
#include <zephyr/net/net_if.h>
#include <zephyr/ztest.h>

#include <gw/gw_app.h>
#include <gw/gw_diag.h>
#include <gw/gw_fault.h>
#include <gw/gw_health.h>

DEFINE_FFF_GLOBALS;

static bool wait_for(bool (*cond)(void), int ms)
{
	for (int i = 0; i < ms / 10; i++) {
		if (cond()) {
			return true;
		}
		k_sleep(K_MSEC(10));
	}
	return cond();
}

static bool udp_ready(void)
{
	return gw_diag_udp_ready();
}

static int get_state_active(const struct device *dev, enum can_state *state,
			    struct can_bus_err_cnt *err_cnt)
{
	ARG_UNUSED(dev);
	*state = CAN_STATE_ERROR_ACTIVE;
	if (err_cnt != NULL) {
		*err_cnt = (struct can_bus_err_cnt){0};
	}
	return 0;
}

static void before(void *f)
{
	ARG_UNUSED(f);
	/* fake CAN resets all fakes before each test; CAN stays healthy here */
	fake_can_get_state_fake.custom_fake = get_state_active;
}

ZTEST_SUITE(eth_link, NULL, NULL, before, NULL, NULL);

ZTEST(eth_link, test_interface_down_and_up)
{
	struct net_if *iface = net_if_get_default();

	zassert_not_null(iface);
	zassert_ok(gw_app_init(&gw_routes_default));
	zassert_true(wait_for(udp_ready, 2000), "diagnostic socket bound");

	gw_health_poll();
	zassert_equal(gw_health_eth_state(), GW_ETH_UP);
	zassert_equal(gw_health_state(), GW_SYS_RUNNING);

	zassert_ok(net_if_down(iface));
	gw_health_poll();
	zassert_equal(gw_health_eth_state(), GW_ETH_DOWN);
	zassert_true(gw_fault_is_active(GW_FAULT_ETH_LINK_DOWN));
	zassert_equal(gw_health_state(), GW_SYS_DEGRADED, "CAN keeps running, degraded");

	zassert_ok(net_if_up(iface));
	gw_health_poll();
	zassert_equal(gw_health_eth_state(), GW_ETH_UP);
	zassert_false(gw_fault_is_active(GW_FAULT_ETH_LINK_DOWN));
	zassert_equal(gw_health_state(), GW_SYS_RUNNING);
	zassert_equal(gw_fault_count(GW_FAULT_ETH_LINK_DOWN), 1);
}
