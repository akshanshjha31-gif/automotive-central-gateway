/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gw/gw_frame.h>

enum gw_status gw_frame_validate(const struct gw_frame *f)
{
	if (f->src_if >= GW_IF_COUNT) {
		return GW_ERR_FRAME_SRC_IF;
	}
	if ((f->flags & ~GW_FRAME_FLAGS_VALID) != 0U) {
		return GW_ERR_FRAME_FLAGS;
	}
	if (f->len > GW_CAN_MAX_LEN) {
		return GW_ERR_FRAME_LEN;
	}
	if ((f->flags & GW_FRAME_EXT) != 0U) {
		if (f->id > GW_EXT_ID_MAX) {
			return GW_ERR_FRAME_ID_RANGE;
		}
	} else if (f->id > GW_STD_ID_MAX) {
		return GW_ERR_FRAME_ID_RANGE;
	}
	return GW_OK;
}

const char *gw_status_str(enum gw_status st)
{
	switch (st) {
	case GW_OK:
		return "OK";
	case GW_ERR_FRAME_SRC_IF:
		return "FRAME_SRC_IF";
	case GW_ERR_FRAME_FLAGS:
		return "FRAME_FLAGS";
	case GW_ERR_FRAME_LEN:
		return "FRAME_LEN";
	case GW_ERR_FRAME_ID_RANGE:
		return "FRAME_ID_RANGE";
	case GW_ERR_FRAME_FD_UNSUPPORTED:
		return "FRAME_FD_UNSUPPORTED";
	case GW_ERR_CFG_NULL:
		return "CFG_NULL";
	case GW_ERR_CFG_EMPTY:
		return "CFG_EMPTY";
	case GW_ERR_CFG_TOO_MANY:
		return "CFG_TOO_MANY";
	case GW_ERR_CFG_SRC_IF:
		return "CFG_SRC_IF";
	case GW_ERR_CFG_ID_RANGE:
		return "CFG_ID_RANGE";
	case GW_ERR_CFG_ID_NOT_IN_MASK:
		return "CFG_ID_NOT_IN_MASK";
	case GW_ERR_CFG_DST_EMPTY:
		return "CFG_DST_EMPTY";
	case GW_ERR_CFG_DST_INVALID:
		return "CFG_DST_INVALID";
	case GW_ERR_CFG_DST_IS_SRC:
		return "CFG_DST_IS_SRC";
	case GW_ERR_CFG_DROP_HAS_DST:
		return "CFG_DROP_HAS_DST";
	case GW_ERR_CFG_LEN_RANGE:
		return "CFG_LEN_RANGE";
	case GW_ERR_CFG_FRAME_TYPE:
		return "CFG_FRAME_TYPE";
	case GW_ERR_CFG_ACTION:
		return "CFG_ACTION";
	case GW_ERR_CFG_SHADOWED:
		return "CFG_SHADOWED";
	case GW_ERR_CFG_LOOP:
		return "CFG_LOOP";
	}
	return "UNKNOWN";
}
