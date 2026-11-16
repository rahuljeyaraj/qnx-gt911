/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Byte-level GT911 helpers with no I/O: the configuration checksum and the
 * parsing of a coordinate report. Portable C99, tested on the host.
 */

#ifndef GT911_REPORT_H
#define GT911_REPORT_H

#include <stdbool.h>
#include <stdint.h>

#include "gt911_reg.h"

/* One touch point as the chip reports it. */
struct gt911_point {
	uint8_t id; /* track ID */
	uint16_t x;
	uint16_t y;
	uint16_t size;
};

/* One coordinate report. */
struct gt911_report {
	bool ready; /* the chip had a report; the rest is valid */
	bool large; /* large touch, such as a palm */
	uint8_t n;  /* number of points in pt[] */
	struct gt911_point pt[GT911_MAX_POINTS];
};

uint8_t gt911_cfg_checksum(const uint8_t *cfg);
int gt911_parse_report(const uint8_t *raw, uint8_t max,
    struct gt911_report *rep);

#endif /* GT911_REPORT_H */
