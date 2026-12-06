/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Health monitor: overall system state, Ethernet state, periodic sampling.
 */

#ifndef GW_HEALTH_H_
#define GW_HEALTH_H_

#include <gw/gw_types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Values are part of the diagnostic protocol. */
enum gw_sys_state {
	GW_SYS_INIT = 0,
	GW_SYS_RUNNING = 1,  /**< all configured functions operational */
	GW_SYS_DEGRADED = 2, /**< forwarding active, some channel/link faulty */
	GW_SYS_SAFE = 3,     /**< no forwarding (e.g. invalid configuration);
			       *   diagnostics remain available */
};

enum gw_eth_state {
	GW_ETH_NOT_PRESENT = 0, /**< built without networking */
	GW_ETH_NOT_READY = 1,   /**< socket not bound yet, or bind failed and retrying */
	GW_ETH_DOWN = 2,        /**< interface down / no carrier */
	GW_ETH_UP = 3,
};

/** Start periodic health sampling (system work queue). */
int gw_health_start(void);

/** Run one health sampling step now (also used by tests). */
void gw_health_poll(void);

/** Latch SAFE state (only cleared by reset). */
void gw_health_enter_safe(void);

/** Mark initialisation finished; state becomes RUNNING/DEGRADED. */
void gw_health_init_done(void);

enum gw_sys_state gw_health_state(void);

enum gw_eth_state gw_health_eth_state(void);

#ifdef __cplusplus
}
#endif

#endif /* GW_HEALTH_H_ */
