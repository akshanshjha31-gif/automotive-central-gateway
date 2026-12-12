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

/* Faults that make the gateway DEGRADED while active. Event faults (one bad
 * frame, one queue overflow) are counted but do not change the state.
 */
#define DEGRADING_FAULTS                                                                           \
	(BIT(GW_FAULT_CAN_INIT) | BIT(GW_FAULT_CAN_BUS_OFF) | BIT(GW_FAULT_CAN_ERROR_PASSIVE) |    \
	 BIT(GW_FAULT_ETH_INIT) | BIT(GW_FAULT_ETH_LINK_DOWN))

static const char *const state_names[] = {
	[GW_SYS_INIT] = "INIT",
	[GW_SYS_RUNNING] = "RUNNING",
	[GW_SYS_DEGRADED] = "DEGRADED",
	[GW_SYS_SAFE] = "SAFE",
};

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

/* Clear CAN condition faults once no channel is in that state any more.
 * They are set from the driver's state callback in gw_can.c; recovery
 * from bus-off itself is done by the controller (ISO 11898-1: 128 x 11
 * recessive bits), we only observe it here.
 */
static void update_can_faults(void)
{
	bool any_bus_off = false;
	bool any_passive = false;

	for (unsigned int ch = 0; ch < GW_CAN_CHANNEL_COUNT; ch++) {
		enum gw_can_ch_state st = gw_can_channel_state(ch);

		any_bus_off |= (st == GW_CH_BUS_OFF);
		any_passive |= (st == GW_CH_ERROR_PASSIVE);
	}

	if (!any_bus_off && gw_fault_clear_active(GW_FAULT_CAN_BUS_OFF)) {
		LOG_INF("CAN bus-off recovered");
	}
	if (!any_passive) {
		(void)gw_fault_clear_active(GW_FAULT_CAN_ERROR_PASSIVE);
	}
}

static void update_eth_fault(void)
{
	if (eth_now() == GW_ETH_DOWN) {
		if (gw_fault_set_active(GW_FAULT_ETH_LINK_DOWN, 0)) {
			LOG_WRN("Ethernet interface down");
		}
	} else if (gw_fault_clear_active(GW_FAULT_ETH_LINK_DOWN)) {
		LOG_INF("Ethernet interface up");
	}
}

/* SAFE is latched and wins over everything; INIT holds until
 * gw_health_init_done(); after that any degrading fault means DEGRADED.
 */
static enum gw_sys_state evaluate_state(void)
{
	if (atomic_get(&safe_latched) != 0) {
		return GW_SYS_SAFE;
	}
	if (atomic_get(&init_done) == 0) {
		return GW_SYS_INIT;
	}
	if ((gw_fault_active_mask() & DEGRADING_FAULTS) != 0U) {
		return GW_SYS_DEGRADED;
	}
	return GW_SYS_RUNNING;
}

void gw_health_poll(void)
{
	enum gw_sys_state next;
	enum gw_sys_state prev;

	update_can_faults();
	update_eth_fault();
	gw_diag_lease_check(k_uptime_get_32());

	next = evaluate_state();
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
