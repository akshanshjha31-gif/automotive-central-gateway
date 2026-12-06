/*
 * SPDX-License-Identifier: Apache-2.0
 * Unit tests: routing table validation and lookup
 * (REQ-RT-01..REQ-RT-08, REQ-CFG-02).
 */

#include <zephyr/ztest.h>
#include <zephyr/sys/util.h>
#include <gw/gw_route.h>

#define FWD(_src, _id, _mask, _dst)                                                                \
	{.name = #_src "_" #_id,                                                                   \
	 .id = (_id),                                                                              \
	 .mask = (_mask),                                                                          \
	 .src_if = (_src),                                                                         \
	 .ext = 0,                                                                                 \
	 .frame_type = GW_MATCH_DATA,                                                              \
	 .action = GW_ROUTE_FORWARD,                                                               \
	 .dst_mask = (_dst),                                                                       \
	 .min_len = 0,                                                                             \
	 .max_len = 8}

#define TABLE(arr) ((struct gw_route_table){.rules = (arr), .count = ARRAY_SIZE(arr)})

static struct gw_frame frame(uint8_t src, uint32_t id, uint8_t len, uint8_t flags)
{
	return (struct gw_frame){.id = id, .len = len, .flags = flags, .src_if = src};
}

static enum gw_status validate(const struct gw_route_rule *rules, size_t n, int *bad, int *other)
{
	struct gw_route_table t = {.rules = rules, .count = n};

	return gw_route_table_validate(&t, bad, other);
}

ZTEST_SUITE(gw_route, NULL, NULL, NULL, NULL, NULL);

/* ---------------- validation: positive ---------------- */

ZTEST(gw_route, test_valid_table)
{
	static const struct gw_route_rule r[] = {
		FWD(GW_IF_CAN0, 0x100, 0x7FF, GW_IF_BIT(GW_IF_CAN1) | GW_IF_BIT(GW_IF_ETH)),
		FWD(GW_IF_CAN1, 0x200, 0x7FF, GW_IF_BIT(GW_IF_CAN0)),
		FWD(GW_IF_ETH, 0x300, 0x7F0, GW_IF_BIT(GW_IF_CAN1)),
	};
	int bad = 99;
	int other = 99;

	zassert_equal(validate(r, ARRAY_SIZE(r), &bad, &other), GW_OK);
	zassert_equal(bad, -1);
	zassert_equal(other, -1);
}

ZTEST(gw_route, test_generated_default_table_is_valid)
{
	/* The table generated from config/routes.yaml must pass the C
	 * validator too (Python and C rule sets agree on it).
	 */
	zassert_equal(gw_route_table_validate(&gw_routes_default, NULL, NULL), GW_OK);
	zassert_true(gw_routes_default.count > 0);
}

/* ---------------- validation: negative ---------------- */

ZTEST(gw_route, test_null_and_empty)
{
	struct gw_route_table empty = {.rules = NULL, .count = 0};
	struct gw_route_table null_rules = {.rules = NULL, .count = 3};

	zassert_equal(gw_route_table_validate(NULL, NULL, NULL), GW_ERR_CFG_NULL);
	zassert_equal(gw_route_table_validate(&empty, NULL, NULL), GW_ERR_CFG_EMPTY);
	zassert_equal(gw_route_table_validate(&null_rules, NULL, NULL), GW_ERR_CFG_NULL);
}

ZTEST(gw_route, test_too_many_rules)
{
	struct gw_route_rule r[CONFIG_GW_MAX_ROUTES + 1];

	for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
		r[i] = (struct gw_route_rule)FWD(GW_IF_CAN0, (uint32_t)i, 0x7FF,
						 GW_IF_BIT(GW_IF_CAN1));
	}
	zassert_equal(validate(r, CONFIG_GW_MAX_ROUTES, NULL, NULL), GW_OK);
	zassert_equal(validate(r, ARRAY_SIZE(r), NULL, NULL), GW_ERR_CFG_TOO_MANY);
}

ZTEST(gw_route, test_rule_field_errors)
{
	struct {
		struct gw_route_rule rule;
		enum gw_status expect;
	} cases[] = {
		{FWD(GW_IF_COUNT, 0x1, 0x7FF, GW_IF_BIT(GW_IF_CAN1)), GW_ERR_CFG_SRC_IF},
		{FWD(GW_IF_CAN0, 0x800, 0xFFF, GW_IF_BIT(GW_IF_CAN1)), GW_ERR_CFG_ID_RANGE},
		{FWD(GW_IF_CAN0, 0x101, 0x700, GW_IF_BIT(GW_IF_CAN1)), GW_ERR_CFG_ID_NOT_IN_MASK},
		{FWD(GW_IF_CAN0, 0x1, 0x7FF, 0), GW_ERR_CFG_DST_EMPTY},
		{FWD(GW_IF_CAN0, 0x1, 0x7FF, 0x08), GW_ERR_CFG_DST_INVALID},
		{FWD(GW_IF_CAN0, 0x1, 0x7FF, GW_IF_BIT(GW_IF_CAN0)), GW_ERR_CFG_DST_IS_SRC},
		{FWD(GW_IF_ETH, 0x1, 0x7FF, GW_IF_BIT(GW_IF_ETH)), GW_ERR_CFG_DST_IS_SRC},
	};

	for (size_t i = 0; i < ARRAY_SIZE(cases); i++) {
		int bad = -5;

		zassert_equal(validate(&cases[i].rule, 1, &bad, NULL), cases[i].expect,
			      "case %zu: got %s", i,
			      gw_status_str(validate(&cases[i].rule, 1, NULL, NULL)));
		zassert_equal(bad, 0, "case %zu", i);
	}
}

ZTEST(gw_route, test_drop_with_destination_is_contradictory)
{
	struct gw_route_rule r = FWD(GW_IF_CAN0, 0x1, 0x7FF, GW_IF_BIT(GW_IF_CAN1));

	r.action = GW_ROUTE_DROP;
	zassert_equal(validate(&r, 1, NULL, NULL), GW_ERR_CFG_DROP_HAS_DST);
	r.dst_mask = 0;
	zassert_equal(validate(&r, 1, NULL, NULL), GW_OK);
	r.action = 7;
	zassert_equal(validate(&r, 1, NULL, NULL), GW_ERR_CFG_ACTION);
}

ZTEST(gw_route, test_len_and_type_errors)
{
	struct gw_route_rule r = FWD(GW_IF_CAN0, 0x1, 0x7FF, GW_IF_BIT(GW_IF_CAN1));

	r.min_len = 5;
	r.max_len = 4;
	zassert_equal(validate(&r, 1, NULL, NULL), GW_ERR_CFG_LEN_RANGE);
	r.min_len = 0;
	r.max_len = 9;
	zassert_equal(validate(&r, 1, NULL, NULL), GW_ERR_CFG_LEN_RANGE);
	r.max_len = 8;
	r.frame_type = 3;
	zassert_equal(validate(&r, 1, NULL, NULL), GW_ERR_CFG_FRAME_TYPE);
}

ZTEST(gw_route, test_ext_ranges)
{
	struct gw_route_rule r = FWD(GW_IF_CAN0, 0x18FEF100, 0x1FFFFF00, GW_IF_BIT(GW_IF_ETH));

	zassert_equal(validate(&r, 1, NULL, NULL), GW_ERR_CFG_ID_RANGE, "29-bit id in std rule");
	r.ext = 1;
	zassert_equal(validate(&r, 1, NULL, NULL), GW_OK);
	r.mask = 0x3FFFFFFF;
	zassert_equal(validate(&r, 1, NULL, NULL), GW_ERR_CFG_ID_RANGE);
}

ZTEST(gw_route, test_shadowed_rule_detected)
{
	static const struct gw_route_rule r[] = {
		FWD(GW_IF_CAN0, 0x100, 0x700, GW_IF_BIT(GW_IF_ETH)),  /* 0x100..0x1FF */
		FWD(GW_IF_CAN0, 0x123, 0x7FF, GW_IF_BIT(GW_IF_CAN1)), /* inside -> dead */
	};
	int bad, other;

	zassert_equal(validate(r, 2, &bad, &other), GW_ERR_CFG_SHADOWED);
	zassert_equal(bad, 1);
	zassert_equal(other, 0);
}

ZTEST(gw_route, test_specific_before_general_is_not_shadowed)
{
	static const struct gw_route_rule r[] = {
		FWD(GW_IF_CAN0, 0x123, 0x7FF, GW_IF_BIT(GW_IF_CAN1)),
		FWD(GW_IF_CAN0, 0x100, 0x700, GW_IF_BIT(GW_IF_ETH)),
	};

	zassert_equal(validate(r, 2, NULL, NULL), GW_OK);
}

ZTEST(gw_route, test_partial_len_overlap_not_shadowed)
{
	struct gw_route_rule r[2] = {
		FWD(GW_IF_CAN0, 0x100, 0x7FF, GW_IF_BIT(GW_IF_CAN1)),
		FWD(GW_IF_CAN0, 0x100, 0x7FF, GW_IF_BIT(GW_IF_ETH)),
	};

	r[0].max_len = 4; /* first covers len 0..4 only */
	zassert_equal(validate(r, 2, NULL, NULL), GW_OK);
	r[0].max_len = 8;
	zassert_equal(validate(r, 2, NULL, NULL), GW_ERR_CFG_SHADOWED);
}

ZTEST(gw_route, test_bidirectional_overlap_is_loop)
{
	static const struct gw_route_rule r[] = {
		FWD(GW_IF_CAN0, 0x150, 0x7FF, GW_IF_BIT(GW_IF_CAN1)),
		FWD(GW_IF_CAN1, 0x100, 0x700, GW_IF_BIT(GW_IF_CAN0)),
	};
	int bad, other;

	zassert_equal(validate(r, 2, &bad, &other), GW_ERR_CFG_LOOP);
	zassert_equal(bad, 1);
	zassert_equal(other, 0);
}

ZTEST(gw_route, test_bidirectional_disjoint_ids_ok)
{
	static const struct gw_route_rule r[] = {
		FWD(GW_IF_CAN0, 0x150, 0x7FF, GW_IF_BIT(GW_IF_CAN1)),
		FWD(GW_IF_CAN1, 0x250, 0x7FF, GW_IF_BIT(GW_IF_CAN0)),
	};

	zassert_equal(validate(r, 2, NULL, NULL), GW_OK);
}

ZTEST(gw_route, test_eth_can_loop_detected)
{
	static const struct gw_route_rule r[] = {
		FWD(GW_IF_ETH, 0x300, 0x7F0, GW_IF_BIT(GW_IF_CAN1)),
		FWD(GW_IF_CAN1, 0x305, 0x7FF, GW_IF_BIT(GW_IF_ETH)),
	};

	zassert_equal(validate(r, 2, NULL, NULL), GW_ERR_CFG_LOOP);
}

/* ---------------- lookup ---------------- */

static const struct gw_route_rule lookup_rules[] = {
	/* 0: exact std id, len 8 only */
	{.name = "exact",
	 .id = 0x100,
	 .mask = 0x7FF,
	 .src_if = GW_IF_CAN0,
	 .frame_type = GW_MATCH_DATA,
	 .action = GW_ROUTE_FORWARD,
	 .dst_mask = GW_IF_BIT(GW_IF_CAN1),
	 .min_len = 8,
	 .max_len = 8},
	/* 1: drop range 0x7E0..0x7EF any type */
	{.name = "drop",
	 .id = 0x7E0,
	 .mask = 0x7F0,
	 .src_if = GW_IF_CAN0,
	 .frame_type = GW_MATCH_ANY,
	 .action = GW_ROUTE_DROP,
	 .min_len = 0,
	 .max_len = 8},
	/* 2: ext range */
	{.name = "ext",
	 .id = 0x18FEF100,
	 .mask = 0x1FFFFF00,
	 .src_if = GW_IF_CAN0,
	 .ext = 1,
	 .frame_type = GW_MATCH_DATA,
	 .action = GW_ROUTE_FORWARD,
	 .dst_mask = GW_IF_BIT(GW_IF_ETH),
	 .min_len = 0,
	 .max_len = 8},
	/* 3: RTR only on can1 */
	{.name = "rtr",
	 .id = 0x200,
	 .mask = 0x7FF,
	 .src_if = GW_IF_CAN1,
	 .frame_type = GW_MATCH_RTR,
	 .action = GW_ROUTE_FORWARD,
	 .dst_mask = GW_IF_BIT(GW_IF_CAN0),
	 .min_len = 0,
	 .max_len = 8},
};
static const struct gw_route_table lookup_table = TABLE(lookup_rules);

ZTEST(gw_route, test_lookup_table_valid)
{
	zassert_equal(gw_route_table_validate(&lookup_table, NULL, NULL), GW_OK);
}

ZTEST(gw_route, test_lookup_exact_match)
{
	struct gw_frame f = frame(GW_IF_CAN0, 0x100, 8, 0);

	zassert_equal(gw_route_lookup(&lookup_table, &f), 0);
}

ZTEST(gw_route, test_lookup_length_filter)
{
	struct gw_frame f = frame(GW_IF_CAN0, 0x100, 7, 0);

	zassert_equal(gw_route_lookup(&lookup_table, &f), GW_ROUTE_NO_MATCH);
}

ZTEST(gw_route, test_lookup_source_interface_matters)
{
	struct gw_frame f = frame(GW_IF_CAN1, 0x100, 8, 0);

	zassert_equal(gw_route_lookup(&lookup_table, &f), GW_ROUTE_NO_MATCH);
}

ZTEST(gw_route, test_lookup_masked_range)
{
	for (uint32_t id = 0x7E0; id <= 0x7EF; id++) {
		struct gw_frame f = frame(GW_IF_CAN0, id, 3, 0);

		zassert_equal(gw_route_lookup(&lookup_table, &f), 1, "id 0x%x", id);
	}
	struct gw_frame outside = frame(GW_IF_CAN0, 0x7F0, 3, 0);

	zassert_equal(gw_route_lookup(&lookup_table, &outside), GW_ROUTE_NO_MATCH);
}

ZTEST(gw_route, test_lookup_std_vs_ext_not_confused)
{
	/* Same numeric id as an std frame must not match the ext rule and
	 * vice versa.
	 */
	struct gw_frame ext = frame(GW_IF_CAN0, 0x18FEF1AB, 8, GW_FRAME_EXT);
	struct gw_frame ext_as_std = frame(GW_IF_CAN0, 0x100, 8, GW_FRAME_EXT);

	zassert_equal(gw_route_lookup(&lookup_table, &ext), 2);
	zassert_equal(gw_route_lookup(&lookup_table, &ext_as_std), GW_ROUTE_NO_MATCH);
}

ZTEST(gw_route, test_lookup_frame_type)
{
	struct gw_frame rtr = frame(GW_IF_CAN1, 0x200, 0, GW_FRAME_RTR);
	struct gw_frame data = frame(GW_IF_CAN1, 0x200, 0, 0);
	struct gw_frame rtr_drop = frame(GW_IF_CAN0, 0x7E1, 0, GW_FRAME_RTR);

	zassert_equal(gw_route_lookup(&lookup_table, &rtr), 3);
	zassert_equal(gw_route_lookup(&lookup_table, &data), GW_ROUTE_NO_MATCH);
	zassert_equal(gw_route_lookup(&lookup_table, &rtr_drop), 1, "ANY matches RTR");
}

ZTEST(gw_route, test_lookup_first_match_wins)
{
	static const struct gw_route_rule r[] = {
		FWD(GW_IF_CAN0, 0x123, 0x7FF, GW_IF_BIT(GW_IF_CAN1)),
		FWD(GW_IF_CAN0, 0x100, 0x700, GW_IF_BIT(GW_IF_ETH)),
	};
	struct gw_route_table t = TABLE(r);
	struct gw_frame a = frame(GW_IF_CAN0, 0x123, 1, 0);
	struct gw_frame b = frame(GW_IF_CAN0, 0x124, 1, 0);

	zassert_equal(gw_route_lookup(&t, &a), 0);
	zassert_equal(gw_route_lookup(&t, &b), 1);
}
