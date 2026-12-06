/*
 * Copyright (c) 2026 Akshansh Jha
 * SPDX-License-Identifier: Apache-2.0
 *
 * Frame validation. Hardware independent.
 */

#ifndef GW_FRAME_H_
#define GW_FRAME_H_

#include <gw/gw_types.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Validate a gateway frame.
 *
 * Checks: source interface, flag bits, payload length (0..8) and that the
 * identifier fits the 11-bit or 29-bit range selected by GW_FRAME_EXT.
 *
 * @return GW_OK or the first GW_ERR_FRAME_* code found.
 */
enum gw_status gw_frame_validate(const struct gw_frame *f);

#ifdef __cplusplus
}
#endif

#endif /* GW_FRAME_H_ */
