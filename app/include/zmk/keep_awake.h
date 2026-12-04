/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Read-only view of the keep-awake behavior's state. */
bool zmk_keep_awake_is_active(void);
/* F24 taps sent since keep-awake was switched on. */
uint32_t zmk_keep_awake_taps(void);
