/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Health monitor. Runs as a delayable work item on the system work queue
 * every CONFIG_GW_HEALTH_PERIOD_MS. Each step is short and non-blocking
 * (state reads, atomics, one mutex-protected lease check).
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#if defined(CONFIG_NETWORKING)
#include <zephyr/net/net_if.h>
#endif

#include <gw/gw_can.h>
#include <gw/gw_diag.h>
#include <gw/gw_fault.h>
#include <gw/gw_health.h>

LOG_MODULE_REGISTER(gw_health, CONFIG_GW_LOG_LEVEL);

static atomic_t sys_state = ATOMIC_INIT(GW_SYS_INIT);
static atomic_t safe_latched;
static atomic_t init_done;

static void health_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(health_work, health_work_fn);

/* Faults that make the gateway DEGRADED while active. */
#define DEGRADING_FAULTS                                                                   \
	(BIT(GW_FAULT_CAN_INIT) | BIT(GW_FAULT_CAN_BUS_OFF) |                              \
	 BIT(GW_FAULT_CAN_ERROR_PASSIVE) | BIT(GW_FAULT_ETH_INIT) |                        \
	 BIT(GW_FAULT_ETH_LINK_DOWN))

static const char *const state_names[] = {"INIT", "RUNNING", "DEGRADED", "SAFE"};

/* Current Ethernet state, computed live (no side effects). */
static enum gw_eth_state eth_now(void)
{
#if defined(CONFIG_GW_DIAG_UDP)
	struct net_if *iface = net_if_get_default();

	if (iface == NULL || !net_if_is_up(iface)) {
		return GW_ETH_DOWN;
	}
	return gw_diag_udp_ready() ? GW_ETH_UP : GW_ETH_NOT_READY;
#else
	return GW_ETH_NOT_PRESENT;
#endif
}

void gw_health_poll(void)
{
	bool any_bus_off = false;
	bool any_passive = false;
	enum gw_sys_state next;
	enum gw_sys_state prev;

	for (unsigned int ch = 0; ch < GW_CAN_CHANNEL_COUNT; ch++) {
		enum gw_can_ch_state st = gw_can_channel_state(ch);

		any_bus_off |= (st == GW_CH_BUS_OFF);
		any_passive |= (st == GW_CH_ERROR_PASSIVE);
	}
	/* Recovery of condition faults: cleared once no channel is affected.
	 * Bus-off recovery itself is performed by the controller/driver
	 * (automatic recovery, ISO 11898-1 128x11 recessive bits).
	 */
	if (!any_bus_off && gw_fault_clear_active(GW_FAULT_CAN_BUS_OFF)) {
		LOG_INF("CAN bus-off recovered");
	}
	if (!any_passive) {
		(void)gw_fault_clear_active(GW_FAULT_CAN_ERROR_PASSIVE);
	}

	if (eth_now() == GW_ETH_DOWN) {
		if (gw_fault_set_active(GW_FAULT_ETH_LINK_DOWN, 0)) {
			LOG_WRN("Ethernet interface down");
		}
	} else if (gw_fault_clear_active(GW_FAULT_ETH_LINK_DOWN)) {
		LOG_INF("Ethernet interface up");
	}

	gw_diag_lease_check(k_uptime_get_32());

	if (atomic_get(&safe_latched) != 0) {
		next = GW_SYS_SAFE;
	} else if (atomic_get(&init_done) == 0) {
		next = GW_SYS_INIT;
	} else if ((gw_fault_active_mask() & DEGRADING_FAULTS) != 0U) {
		next = GW_SYS_DEGRADED;
	} else {
		next = GW_SYS_RUNNING;
	}
	prev = (enum gw_sys_state)atomic_set(&sys_state, next);
	if (prev != next) {
		LOG_INF("system state %s -> %s (active faults 0x%08x)", state_names[prev],
			state_names[next], gw_fault_active_mask());
	}
}

static void health_work_fn(struct k_work *work)
{
	gw_health_poll();
	(void)k_work_reschedule(k_work_delayable_from_work(work),
				K_MSEC(CONFIG_GW_HEALTH_PERIOD_MS));
}

int gw_health_start(void)
{
	return k_work_reschedule(&health_work, K_NO_WAIT) >= 0 ? 0 : -EIO;
}

void gw_health_enter_safe(void)
{
	atomic_set(&safe_latched, 1);
	atomic_set(&sys_state, GW_SYS_SAFE);
}

void gw_health_init_done(void)
{
	atomic_set(&init_done, 1);
	gw_health_poll();
}

enum gw_sys_state gw_health_state(void)
{
	return (enum gw_sys_state)atomic_get(&sys_state);
}

enum gw_eth_state gw_health_eth_state(void)
{
	return eth_now();
}
