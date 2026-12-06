/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/spinlock.h>
#include <zephyr/sys/util.h>
#include <gw/gw_fault.h>

BUILD_ASSERT(GW_FAULT_COUNT <= 32, "active mask is a 32-bit atomic");

static atomic_t counters[GW_FAULT_COUNT];
static atomic_t total;
static atomic_t active;
static struct gw_fault_record last;
static struct k_spinlock last_lock;

static void record(enum gw_fault code, uint32_t detail)
{
	k_spinlock_key_t key;

	(void)atomic_inc(&counters[code]);
	(void)atomic_inc(&total);

	key = k_spin_lock(&last_lock);
	last.code = (uint16_t)code;
	last.detail = detail;
	last.uptime_ms = k_uptime_get_32();
	k_spin_unlock(&last_lock, key);
}

static bool valid(enum gw_fault code)
{
	return code > GW_FAULT_NONE && code < GW_FAULT_COUNT;
}

void gw_fault_report(enum gw_fault code, uint32_t detail)
{
	if (valid(code)) {
		record(code, detail);
	}
}

bool gw_fault_set_active(enum gw_fault code, uint32_t detail)
{
	if (!valid(code)) {
		return false;
	}
	if (atomic_test_and_set_bit(&active, code)) {
		return false; /* already active: not a new occurrence */
	}
	record(code, detail);
	return true;
}

bool gw_fault_clear_active(enum gw_fault code)
{
	return valid(code) && atomic_test_and_clear_bit(&active, code);
}

bool gw_fault_is_active(enum gw_fault code)
{
	return valid(code) && atomic_test_bit(&active, code);
}

uint32_t gw_fault_active_mask(void)
{
	return (uint32_t)atomic_get(&active);
}

uint32_t gw_fault_count(enum gw_fault code)
{
	return valid(code) ? (uint32_t)atomic_get(&counters[code]) : 0U;
}

uint32_t gw_fault_total(void)
{
	return (uint32_t)atomic_get(&total);
}

struct gw_fault_record gw_fault_last(void)
{
	struct gw_fault_record r;
	k_spinlock_key_t key = k_spin_lock(&last_lock);

	r = last;
	k_spin_unlock(&last_lock, key);
	return r;
}

void gw_fault_reset_counters(void)
{
	k_spinlock_key_t key;

	for (size_t i = 0; i < ARRAY_SIZE(counters); i++) {
		atomic_clear(&counters[i]);
	}
	atomic_clear(&total);
	key = k_spin_lock(&last_lock);
	last = (struct gw_fault_record){0};
	k_spin_unlock(&last_lock, key);
}

const char *gw_fault_str(enum gw_fault code)
{
	static const char *const names[GW_FAULT_COUNT] = {
		[GW_FAULT_NONE] = "NONE",
		[GW_FAULT_CFG_INVALID] = "CFG_INVALID",
		[GW_FAULT_CAN_INIT] = "CAN_INIT",
		[GW_FAULT_CAN_BUS_OFF] = "CAN_BUS_OFF",
		[GW_FAULT_CAN_ERROR_PASSIVE] = "CAN_ERROR_PASSIVE",
		[GW_FAULT_CAN_TX_ERROR] = "CAN_TX_ERROR",
		[GW_FAULT_CAN_TX_TIMEOUT] = "CAN_TX_TIMEOUT",
		[GW_FAULT_RX_QUEUE_OVERFLOW] = "RX_QUEUE_OVERFLOW",
		[GW_FAULT_TX_QUEUE_OVERFLOW] = "TX_QUEUE_OVERFLOW",
		[GW_FAULT_STREAM_QUEUE_OVERFLOW] = "STREAM_QUEUE_OVERFLOW",
		[GW_FAULT_INVALID_FRAME] = "INVALID_FRAME",
		[GW_FAULT_INVALID_DIAG_PACKET] = "INVALID_DIAG_PACKET",
		[GW_FAULT_ETH_INIT] = "ETH_INIT",
		[GW_FAULT_ETH_LINK_DOWN] = "ETH_LINK_DOWN",
		[GW_FAULT_DIAG_LEASE_TIMEOUT] = "DIAG_LEASE_TIMEOUT",
		[GW_FAULT_INTERNAL] = "INTERNAL",
	};

	return ((unsigned int)code < GW_FAULT_COUNT) ? names[code] : "UNKNOWN";
}
