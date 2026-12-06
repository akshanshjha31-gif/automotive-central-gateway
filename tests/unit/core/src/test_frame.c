/*
 * SPDX-License-Identifier: Apache-2.0
 * Unit tests: frame validation (REQ-CAN-03, REQ-CAN-04).
 */

#include <zephyr/ztest.h>
#include <gw/gw_frame.h>

static struct gw_frame std_frame(uint32_t id, uint8_t len)
{
	return (struct gw_frame){.id = id, .len = len, .src_if = GW_IF_CAN0};
}

ZTEST_SUITE(gw_frame, NULL, NULL, NULL, NULL, NULL);

ZTEST(gw_frame, test_valid_std_boundaries)
{
	struct gw_frame f = std_frame(0, 0);

	zassert_equal(gw_frame_validate(&f), GW_OK);
	f = std_frame(GW_STD_ID_MAX, 8);
	zassert_equal(gw_frame_validate(&f), GW_OK);
}

ZTEST(gw_frame, test_valid_ext_boundaries)
{
	struct gw_frame f = std_frame(GW_EXT_ID_MAX, 8);

	f.flags = GW_FRAME_EXT;
	zassert_equal(gw_frame_validate(&f), GW_OK);
	f.id = 0;
	zassert_equal(gw_frame_validate(&f), GW_OK);
}

ZTEST(gw_frame, test_std_id_out_of_range)
{
	struct gw_frame f = std_frame(GW_STD_ID_MAX + 1, 1);

	zassert_equal(gw_frame_validate(&f), GW_ERR_FRAME_ID_RANGE);
}

ZTEST(gw_frame, test_ext_id_out_of_range)
{
	struct gw_frame f = std_frame(GW_EXT_ID_MAX + 1, 1);

	f.flags = GW_FRAME_EXT;
	zassert_equal(gw_frame_validate(&f), GW_ERR_FRAME_ID_RANGE);
}

ZTEST(gw_frame, test_len_too_long)
{
	struct gw_frame f = std_frame(0x100, 9);

	zassert_equal(gw_frame_validate(&f), GW_ERR_FRAME_LEN);
	f.len = 255;
	zassert_equal(gw_frame_validate(&f), GW_ERR_FRAME_LEN);
}

ZTEST(gw_frame, test_unknown_flags)
{
	struct gw_frame f = std_frame(0x100, 1);

	f.flags = 0x04;
	zassert_equal(gw_frame_validate(&f), GW_ERR_FRAME_FLAGS);
}

ZTEST(gw_frame, test_bad_source_interface)
{
	struct gw_frame f = std_frame(0x100, 1);

	f.src_if = GW_IF_COUNT;
	zassert_equal(gw_frame_validate(&f), GW_ERR_FRAME_SRC_IF);
}

ZTEST(gw_frame, test_rtr_is_valid)
{
	struct gw_frame f = std_frame(0x100, 4);

	f.flags = GW_FRAME_RTR;
	zassert_equal(gw_frame_validate(&f), GW_OK);
}

ZTEST(gw_frame, test_status_strings)
{
	zassert_str_equal(gw_status_str(GW_OK), "OK");
	zassert_str_equal(gw_status_str(GW_ERR_CFG_LOOP), "CFG_LOOP");
	zassert_str_equal(gw_status_str((enum gw_status)999), "UNKNOWN");
}
