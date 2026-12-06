/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef GW_APP_H_
#define GW_APP_H_

#include <gw/gw_route.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Bring up the gateway with routing table @p routes.
 *
 *  1. Health monitor (reports INIT until step 5).
 *  2. Install and validate the routing table.
 *     Invalid -> SAFE state: CAN is not started, nothing is forwarded,
 *     diagnostics stay available so the fault can be read out.
 *  3. CAN channels (a failed channel is reported; others keep running).
 *  4. Routing thread, then the diagnostics transport (if enabled).
 *  5. Mark init done -> RUNNING or DEGRADED.
 *
 * @retval 0 forwarding active
 * @retval -EINVAL invalid routing table, gateway in SAFE state
 */
int gw_app_init(const struct gw_route_table *routes);

#ifdef __cplusplus
}
#endif

#endif /* GW_APP_H_ */
