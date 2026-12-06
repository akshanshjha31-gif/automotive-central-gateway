/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <gw/gw_app.h>
#include <gw/gw_version.h>

LOG_MODULE_REGISTER(gw_main, CONFIG_GW_LOG_LEVEL);

int main(void)
{
	LOG_INF("Automotive Central Gateway %d.%d.%d on %s", GW_FW_VERSION_MAJOR,
		GW_FW_VERSION_MINOR, GW_FW_VERSION_PATCH, CONFIG_BOARD_TARGET);

	/* gw_routes_default is generated from config/routes.yaml at build time */
	(void)gw_app_init(&gw_routes_default);
	return 0;
}
