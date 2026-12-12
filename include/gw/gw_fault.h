/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Fault management: structured fault codes, per-code occurrence counters,
 * active-fault bitmask and last-fault record.
 *
 * All functions are ISR-safe (atomics + spinlock, no logging, no blocking).
 */

#ifndef GW_FAULT_H_
#define GW_FAULT_H_

#include <gw/gw_types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Values are part of the diagnostic protocol. 0 means "no fault". */
enum gw_fault {
	GW_FAULT_NONE = 0,
	GW_FAULT_CFG_INVALID = 1,
	GW_FAULT_CAN_INIT = 2,
	GW_FAULT_CAN_BUS_OFF = 3,
	GW_FAULT_CAN_ERROR_PASSIVE = 4,
	GW_FAULT_CAN_TX_ERROR = 5,
	GW_FAULT_CAN_TX_TIMEOUT = 6,
	GW_FAULT_RX_QUEUE_OVERFLOW = 7,
	GW_FAULT_TX_QUEUE_OVERFLOW = 8,
	GW_FAULT_STREAM_QUEUE_OVERFLOW = 9,
	GW_FAULT_INVALID_FRAME = 10,
	GW_FAULT_INVALID_DIAG_PACKET = 11,
	GW_FAULT_ETH_INIT = 12,
	GW_FAULT_ETH_LINK_DOWN = 13,
	GW_FAULT_DIAG_LEASE_TIMEOUT = 14,
	GW_FAULT_INTERNAL = 15,
	GW_FAULT_COUNT
};

/**
 * Faults are either:
 *  - EVENT faults: counted each occurrence, never "active"
 *    (e.g. one invalid frame), or
 *  - CONDITION faults: set active while the condition persists and
 *    cleared on recovery (e.g. bus-off, link down, invalid config).
 */
struct gw_fault_record {
	uint16_t code; /**< enum gw_fault */
	uint16_t reserved;
	uint32_t detail;    /**< code-specific, e.g. channel or error number */
	uint32_t uptime_ms; /**< k_uptime_get_32() at the time of the fault */
};

/**
 * Pack a fault detail word: upper 16 bits = where (channel / interface /
 * status code), lower 16 bits = what (errno, status, rule index).
 * Example: CAN_TX_ERROR on can1 with -EIO gives 0x00010005.
 */
#define GW_FAULT_DETAIL(hi, lo) ((((uint32_t)(hi) & 0xFFFFU) << 16) | ((uint32_t)(lo) & 0xFFFFU))

/** Record one occurrence of an EVENT fault. */
void gw_fault_report(enum gw_fault code, uint32_t detail);

/**
 * Set a CONDITION fault active. Counts an occurrence only on the
 * inactive -> active transition.
 * @return true if this call made the fault active.
 */
bool gw_fault_set_active(enum gw_fault code, uint32_t detail);

/** Clear a CONDITION fault. @return true if it was active. */
bool gw_fault_clear_active(enum gw_fault code);

bool gw_fault_is_active(enum gw_fault code);
uint32_t gw_fault_active_mask(void);
uint32_t gw_fault_count(enum gw_fault code);
uint32_t gw_fault_total(void);
struct gw_fault_record gw_fault_last(void);

/** Clear occurrence counters and last record (active faults are kept). */
void gw_fault_reset_counters(void);

const char *gw_fault_str(enum gw_fault code);

#ifdef __cplusplus
}
#endif

#endif /* GW_FAULT_H_ */
