/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stddef.h>
#include <string.h>

#include "gt911_report.h"

static uint16_t
get_le16(const uint8_t *p)
{
	return ((uint16_t)(p[0] | p[1] << 8));
}

/*
 * Returns the checksum for the GT911_CFG_LEN configuration bytes at cfg,
 * the value for GT911_REG_CFG_CHKSUM. PG section 3.2 says which bytes the
 * checksum covers but not how it is formed. This is the two's complement
 * of their 8-bit sum, so the bytes and the checksum add up to 0 modulo
 * 256. Any thread.
 */
uint8_t
gt911_cfg_checksum(const uint8_t *cfg)
{
	unsigned int sum;
	size_t i;

	sum = 0;
	for (i = 0; i < GT911_CFG_LEN; i++)
		sum += cfg[i];
	return ((uint8_t)(0u - sum));
}

/*
 * Parses a coordinate report into rep. raw holds the bytes read from
 * GT911_REG_STATUS on (PG section 3.3): at least 1 + GT911_POINT_LEN * max
 * bytes, where max is the number of points the chip is set up to report
 * (values above GT911_MAX_POINTS count as GT911_MAX_POINTS). Any thread.
 *
 * Returns 0 with rep->ready false if the status byte says there is no
 * report: the other bytes are not valid then. Returns 0 with the points in
 * rep if there is one. Returns EBADMSG, with rep->ready true and no
 * points, if the status byte counts more points than max: such a report
 * is damaged and must not turn into touches.
 *
 * The touch-key bit is ignored: the driver does not support touch keys.
 */
int
gt911_parse_report(const uint8_t *raw, uint8_t max, struct gt911_report *rep)
{
	const uint8_t *p;
	uint8_t i, n;

	memset(rep, 0, sizeof(*rep));
	if ((raw[0] & GT911_STATUS_READY) == 0)
		return (0);
	rep->ready = true;
	rep->large = (raw[0] & GT911_STATUS_LARGE) != 0;

	if (max > GT911_MAX_POINTS)
		max = GT911_MAX_POINTS;
	n = raw[0] & GT911_STATUS_NUM_MASK;
	if (n > max)
		return (EBADMSG);

	for (i = 0; i < n; i++) {
		p = raw + 1 + i * GT911_POINT_LEN;
		rep->pt[i].id = p[GT911_POINT_ID];
		rep->pt[i].x = get_le16(p + GT911_POINT_X);
		rep->pt[i].y = get_le16(p + GT911_POINT_Y);
		rep->pt[i].size = get_le16(p + GT911_POINT_SIZE);
	}
	rep->n = n;
	return (0);
}
