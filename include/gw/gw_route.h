/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Routing table: rule definition, validation and lookup. Hardware independent.
 */

#ifndef GW_ROUTE_H_
#define GW_ROUTE_H_

#include <gw/gw_types.h>

#ifdef __cplusplus
extern "C" {
#endif

enum gw_route_action {
	GW_ROUTE_FORWARD = 0,
	GW_ROUTE_DROP = 1,
};

/** Which frame kinds a rule matches. */
enum gw_route_frame_type {
	GW_MATCH_DATA = 0,
	GW_MATCH_RTR = 1,
	GW_MATCH_ANY = 2,
};

/**
 * One routing rule. A frame matches when:
 *   frame.src_if == src_if
 *   && (frame is extended) == ext
 *   && (frame.id & mask) == id
 *   && frame type matches frame_type
 *   && min_len <= frame.len <= max_len
 */
struct gw_route_rule {
	const char *name;
	uint32_t id;
	uint32_t mask;
	uint8_t src_if;
	uint8_t ext;        /**< 0: 11-bit identifiers, 1: 29-bit identifiers */
	uint8_t frame_type; /**< enum gw_route_frame_type */
	uint8_t action;     /**< enum gw_route_action */
	uint8_t dst_mask;   /**< GW_IF_BIT() set of destinations (FORWARD only) */
	uint8_t min_len;
	uint8_t max_len;
};

struct gw_route_table {
	const struct gw_route_rule *rules;
	size_t count;
};

/** Index value meaning "no rule matched". */
#define GW_ROUTE_NO_MATCH (-1)

/**
 * Validate a routing table. Rules (all must hold):
 *  - table non-NULL, 1..CONFIG_GW_MAX_ROUTES rules
 *  - src_if valid; frame_type/action valid
 *  - id and mask fit the 11/29-bit range; id has no bits outside mask
 *  - FORWARD: dst_mask non-empty, only valid interfaces, does not contain src_if
 *  - DROP: dst_mask == 0
 *  - min_len <= max_len <= 8
 *  - no rule is fully shadowed by an earlier rule (it could never match)
 *  - no two FORWARD rules bridge the same identifiers in opposite
 *    directions between the same pair of interfaces (forwarding loop risk)
 *
 * @param bad_index set to the offending rule index (or -1) when non-NULL
 * @param other_index set to the conflicting earlier rule for SHADOWED/LOOP
 *                    errors (or -1) when non-NULL
 */
enum gw_status gw_route_table_validate(const struct gw_route_table *t, int *bad_index,
				       int *other_index);

/**
 * First-match lookup. Bounded: O(t->count) comparisons, no allocation.
 *
 * @return index of the matching rule or GW_ROUTE_NO_MATCH.
 */
int gw_route_lookup(const struct gw_route_table *t, const struct gw_frame *f);

/**
 * Generated default table (from config/routes.yaml) linked into the
 * application. Provided by the build-generated gw_routes_generated.c.
 */
extern const struct gw_route_table gw_routes_default;

#ifdef __cplusplus
}
#endif

#endif /* GW_ROUTE_H_ */
