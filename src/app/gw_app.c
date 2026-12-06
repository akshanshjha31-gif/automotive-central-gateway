/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <gw/gw_app.h>
#include <gw/gw_can.h>
#include <gw/gw_diag.h>
#include <gw/gw_health.h>
#include <gw/gw_router.h>

LOG_MODULE_REGISTER(gw_app, CONFIG_GW_LOG_LEVEL);

int gw_app_init(const struct gw_route_table *routes)
{
	int ret = 0;

	(void)gw_health_start();

	if (gw_router_init(routes) != GW_OK) {
		gw_health_enter_safe();
		LOG_ERR("entering SAFE state: forwarding disabled");
		ret = -EINVAL;
	} else {
		int started = gw_can_init();

		LOG_INF("%d of %u CAN channels started", started, GW_CAN_CHANNEL_COUNT);
		(void)gw_router_start();
	}

#if defined(CONFIG_GW_DIAG_UDP)
	(void)gw_diag_udp_start();
#endif

	gw_health_init_done();
	return ret;
}
