/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Application initialisation and lifecycle.
 *
 * Start-up order:
 *  1. Health monitor (reports INIT until step 5).
 *  2. Install and validate the routing table.
 *     Invalid -> SAFE state: CAN is not started, nothing is forwarded,
 *     diagnostics stay available so the fault can be read out.
 *  3. CAN channels (a failed channel is reported; others keep running).
 *  4. Routing thread, then diagnostics transport.
 *  5. Mark init done -> RUNNING or DEGRADED.
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <gw/gw_can.h>
#include <gw/gw_diag.h>
#include <gw/gw_health.h>
#include <gw/gw_router.h>
#include <gw/gw_version.h>

LOG_MODULE_REGISTER(gw_main, CONFIG_GW_LOG_LEVEL);

int main(void)
{
	LOG_INF("Automotive Central Gateway %d.%d.%d on %s", GW_FW_VERSION_MAJOR,
		GW_FW_VERSION_MINOR, GW_FW_VERSION_PATCH, CONFIG_BOARD_TARGET);

	(void)gw_health_start();

	if (gw_router_init(&gw_routes_default) != GW_OK) {
		gw_health_enter_safe();
		LOG_ERR("entering SAFE state: forwarding disabled");
	} else {
		int started = gw_can_init();

		LOG_INF("%d of %u CAN channels started", started, GW_CAN_CHANNEL_COUNT);
		(void)gw_router_start();
	}

	if (IS_ENABLED(CONFIG_GW_DIAG_UDP)) {
		(void)gw_diag_udp_start();
	}

	gw_health_init_done();
	return 0;
}
