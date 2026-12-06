/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Common types shared by all gateway modules. Hardware independent.
 */

#ifndef GW_TYPES_H_
#define GW_TYPES_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Logical gateway interfaces. Values are part of the diagnostic protocol. */
enum gw_if {
	GW_IF_CAN0 = 0,
	GW_IF_CAN1 = 1,
	GW_IF_ETH = 2,
	GW_IF_COUNT = 3,
};

/** Number of logical CAN channels (GW_IF_CAN0 .. GW_IF_CAN0 + n - 1). */
#define GW_CAN_CHANNEL_COUNT 2U

#define GW_IF_BIT(i)    (1U << (i))
#define GW_IF_MASK_ALL  ((1U << GW_IF_COUNT) - 1U)
#define GW_IF_IS_CAN(i) ((unsigned int)(i) < GW_CAN_CHANNEL_COUNT)

/** Frame flags (subset of classic CAN supported by the gateway). */
#define GW_FRAME_EXT         0x01U /**< 29-bit identifier */
#define GW_FRAME_RTR         0x02U /**< Remote transmission request */
#define GW_FRAME_FLAGS_VALID (GW_FRAME_EXT | GW_FRAME_RTR)

#define GW_STD_ID_MAX  0x7FFU
#define GW_EXT_ID_MAX  0x1FFFFFFFU
#define GW_CAN_MAX_LEN 8U

/**
 * Internal gateway frame. Classic CAN only (no CAN FD).
 * Fixed size (16 bytes) so it can be copied by value through message queues
 * without dynamic allocation: every queue owns its own copy.
 */
struct gw_frame {
	uint32_t id;
	uint8_t len;
	uint8_t flags;
	uint8_t src_if;
	uint8_t reserved;
	uint8_t data[GW_CAN_MAX_LEN];
};

/** Gateway status / error codes. Values are reported over diagnostics. */
enum gw_status {
	GW_OK = 0,
	/* Frame validation */
	GW_ERR_FRAME_SRC_IF = 1,
	GW_ERR_FRAME_FLAGS = 2,
	GW_ERR_FRAME_LEN = 3,
	GW_ERR_FRAME_ID_RANGE = 4,
	GW_ERR_FRAME_FD_UNSUPPORTED = 5,
	/* Route configuration validation */
	GW_ERR_CFG_NULL = 20,
	GW_ERR_CFG_EMPTY = 21,
	GW_ERR_CFG_TOO_MANY = 22,
	GW_ERR_CFG_SRC_IF = 23,
	GW_ERR_CFG_ID_RANGE = 24,
	GW_ERR_CFG_ID_NOT_IN_MASK = 25,
	GW_ERR_CFG_DST_EMPTY = 26,
	GW_ERR_CFG_DST_INVALID = 27,
	GW_ERR_CFG_DST_IS_SRC = 28,
	GW_ERR_CFG_DROP_HAS_DST = 29,
	GW_ERR_CFG_LEN_RANGE = 30,
	GW_ERR_CFG_FRAME_TYPE = 31,
	GW_ERR_CFG_ACTION = 32,
	GW_ERR_CFG_SHADOWED = 33,
	GW_ERR_CFG_LOOP = 34,
};

/** Human-readable name for a gw_status code (never NULL). */
const char *gw_status_str(enum gw_status st);

#ifdef __cplusplus
}
#endif

#endif /* GW_TYPES_H_ */
