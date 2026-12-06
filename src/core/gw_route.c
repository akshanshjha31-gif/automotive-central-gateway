/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Routing table validation and first-match lookup.
 * The same rules are enforced by tools/configuration_validator.py at build
 * time; this C implementation re-validates at start-up (defence in depth,
 * and it is the only check for tables not produced by the generator).
 */

#include <zephyr/kernel.h>
#include <gw/gw_route.h>

static inline uint32_t id_limit(uint8_t ext)
{
	return ext ? GW_EXT_ID_MAX : GW_STD_ID_MAX;
}

/* True if the ID sets matched by a and b intersect. Two masked patterns
 * intersect iff they agree on every bit that both of them care about.
 */
static bool ids_overlap(const struct gw_route_rule *a, const struct gw_route_rule *b)
{
	return ((a->id ^ b->id) & a->mask & b->mask) == 0U;
}

/* True if every frame matched by b is also matched by a. */
static bool rule_covers(const struct gw_route_rule *a, const struct gw_route_rule *b)
{
	if (a->src_if != b->src_if || a->ext != b->ext) {
		return false;
	}
	/* a's cared-about bits must be a subset of b's, and agree on them */
	if ((a->mask & ~b->mask) != 0U || ((a->id ^ b->id) & a->mask) != 0U) {
		return false;
	}
	if (a->frame_type != GW_MATCH_ANY && a->frame_type != b->frame_type) {
		return false;
	}
	return a->min_len <= b->min_len && a->max_len >= b->max_len;
}

static bool types_overlap(uint8_t a, uint8_t b)
{
	return a == GW_MATCH_ANY || b == GW_MATCH_ANY || a == b;
}

static bool lens_overlap(const struct gw_route_rule *a, const struct gw_route_rule *b)
{
	return a->min_len <= b->max_len && b->min_len <= a->max_len;
}

static enum gw_status validate_rule(const struct gw_route_rule *r)
{
	if (r->src_if >= GW_IF_COUNT) {
		return GW_ERR_CFG_SRC_IF;
	}
	if (r->frame_type > GW_MATCH_ANY) {
		return GW_ERR_CFG_FRAME_TYPE;
	}
	if (r->ext > 1U || r->id > id_limit(r->ext) || r->mask > id_limit(r->ext)) {
		return GW_ERR_CFG_ID_RANGE;
	}
	if ((r->id & ~r->mask) != 0U) {
		return GW_ERR_CFG_ID_NOT_IN_MASK;
	}
	if (r->min_len > r->max_len || r->max_len > GW_CAN_MAX_LEN) {
		return GW_ERR_CFG_LEN_RANGE;
	}
	switch (r->action) {
	case GW_ROUTE_FORWARD:
		if (r->dst_mask == 0U) {
			return GW_ERR_CFG_DST_EMPTY;
		}
		if ((r->dst_mask & ~GW_IF_MASK_ALL) != 0U) {
			return GW_ERR_CFG_DST_INVALID;
		}
		if ((r->dst_mask & GW_IF_BIT(r->src_if)) != 0U) {
			return GW_ERR_CFG_DST_IS_SRC;
		}
		break;
	case GW_ROUTE_DROP:
		if (r->dst_mask != 0U) {
			return GW_ERR_CFG_DROP_HAS_DST;
		}
		break;
	default:
		return GW_ERR_CFG_ACTION;
	}
	return GW_OK;
}

enum gw_status gw_route_table_validate(const struct gw_route_table *t, int *bad_index,
				       int *other_index)
{
	int bad = -1;
	int other = -1;
	enum gw_status st = GW_OK;

	if (t == NULL) {
		st = GW_ERR_CFG_NULL;
		goto out;
	}
	if (t->count == 0U) {
		st = GW_ERR_CFG_EMPTY;
		goto out;
	}
	if (t->rules == NULL) {
		st = GW_ERR_CFG_NULL;
		goto out;
	}
	if (t->count > CONFIG_GW_MAX_ROUTES) {
		st = GW_ERR_CFG_TOO_MANY;
		goto out;
	}

	for (size_t i = 0; i < t->count; i++) {
		st = validate_rule(&t->rules[i]);
		if (st != GW_OK) {
			bad = (int)i;
			goto out;
		}
	}

	for (size_t j = 0; j < t->count; j++) {
		const struct gw_route_rule *b = &t->rules[j];

		for (size_t i = 0; i < j; i++) {
			const struct gw_route_rule *a = &t->rules[i];

			if (rule_covers(a, b)) {
				st = GW_ERR_CFG_SHADOWED;
				bad = (int)j;
				other = (int)i;
				goto out;
			}
			/* Bidirectional bridge of the same identifiers: A->B and B->A */
			if (a->action == GW_ROUTE_FORWARD && b->action == GW_ROUTE_FORWARD &&
			    a->src_if != b->src_if && a->ext == b->ext &&
			    (a->dst_mask & GW_IF_BIT(b->src_if)) != 0U &&
			    (b->dst_mask & GW_IF_BIT(a->src_if)) != 0U && ids_overlap(a, b) &&
			    types_overlap(a->frame_type, b->frame_type) && lens_overlap(a, b)) {
				st = GW_ERR_CFG_LOOP;
				bad = (int)j;
				other = (int)i;
				goto out;
			}
		}
	}

out:
	if (bad_index != NULL) {
		*bad_index = bad;
	}
	if (other_index != NULL) {
		*other_index = other;
	}
	return st;
}

int gw_route_lookup(const struct gw_route_table *t, const struct gw_frame *f)
{
	const uint8_t ext = (f->flags & GW_FRAME_EXT) ? 1U : 0U;
	const uint8_t ftype = (f->flags & GW_FRAME_RTR) ? GW_MATCH_RTR : GW_MATCH_DATA;

	for (size_t i = 0; i < t->count; i++) {
		const struct gw_route_rule *r = &t->rules[i];

		if (r->src_if == f->src_if && r->ext == ext && (f->id & r->mask) == r->id &&
		    (r->frame_type == GW_MATCH_ANY || r->frame_type == ftype) &&
		    f->len >= r->min_len && f->len <= r->max_len) {
			return (int)i;
		}
	}
	return GW_ROUTE_NO_MATCH;
}
