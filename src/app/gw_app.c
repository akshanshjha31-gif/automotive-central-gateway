/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <gw/gw_app.h>
#include <gw/gw_can.h>
#include <gw/gw_diag.h>
#include <gw/gw_fault.h>
#include <gw/gw_health.h>
#include <gw/gw_router.h>

LOG_MODULE_REGISTER(gw_app, CONFIG_GW_LOG_LEVEL);

int gw_app_init(const struct gw_route_table *routes)
{
	int ret = 0;
	int err;

	/* Health first, so INIT is reported while the rest comes up. */
	err = gw_health_start();
	if (err != 0) {
		LOG_ERR("health monitor not started (%d)", err);
	}

	if (gw_router_init(routes) != GW_OK) {
		/* Don't start CAN at all: with no trusted table the safest
		 * thing a gateway can do is forward nothing. Diagnostics still
		 * come up below so the fault can be read out.
		 */
		gw_health_enter_safe();
		LOG_ERR("entering SAFE state: forwarding disabled");
		ret = -EINVAL;
	} else {
		int started = gw_can_init();

		LOG_INF("%d of %u CAN channels started", started, GW_CAN_CHANNEL_COUNT);
		err = gw_router_start();
		if (err != 0) {
			LOG_ERR("router thread not started (%d)", err);
			(void)gw_fault_set_active(GW_FAULT_INTERNAL, (uint32_t)(-err));
		}
	}

#if defined(CONFIG_GW_DIAG_UDP)
	err = gw_diag_udp_start();
	if (err != 0) {
		LOG_ERR("diagnostic transport not started (%d)", err);
	}
#endif

	gw_health_init_done();
	return ret;
}
