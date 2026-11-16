/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Tests for gt911_report.c and the register layout in gt911_reg.h. The
 * expected bytes were worked out from the GT911 Programming Guide
 * (sections 1 to 3), independently of the code under test.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "gt911_reg.h"
#include "gt911_report.h"
#include "t.h"

/* A configuration block with the first seven registers set, the rest 0. */
static void
make_cfg(uint8_t *cfg, uint8_t version, uint16_t x_max, uint16_t y_max,
    uint8_t touch_num, uint8_t sw1)
{
	memset(cfg, 0, GT911_CFG_LEN);
	cfg[0] = version;
	cfg[1] = x_max & 0xff;
	cfg[2] = x_max >> 8;
	cfg[3] = y_max & 0xff;
	cfg[4] = y_max >> 8;
	cfg[5] = touch_num;
	cfg[6] = sw1;
}

/* Writes one point of a report at p. */
static void
put_point(uint8_t *p, uint8_t id, uint16_t x, uint16_t y, uint16_t size)
{
	p[0] = id;
	p[1] = x & 0xff;
	p[2] = x >> 8;
	p[3] = y & 0xff;
	p[4] = y >> 8;
	p[5] = size & 0xff;
	p[6] = size >> 8;
	p[7] = 0;
}

static bool
point_is(const struct gt911_point *pt, uint8_t id, uint16_t x, uint16_t y,
    uint16_t size)
{
	bool ok;

	ok = T_EQ_U32(pt->id, id);
	ok &= T_EQ_U32(pt->x, x);
	ok &= T_EQ_U32(pt->y, y);
	ok &= T_EQ_U32(pt->size, size);
	return (ok);
}

/* Addresses and lengths as they go on the bus. */
static void
test_register_layout(void)
{
	T_EQ_U32(GT911_ADDR_LOW << 1, 0xba);
	T_EQ_U32(GT911_ADDR_LOW << 1 | 1, 0xbb);
	T_EQ_U32(GT911_ADDR_HIGH << 1, 0x28);
	T_EQ_U32(GT911_ADDR_HIGH << 1 | 1, 0x29);

	T_EQ_U32(GT911_REG_PRODUCT_ID >> 8, 0x81);
	T_EQ_U32(GT911_REG_PRODUCT_ID & 0xff, 0x40);
	T_EQ_U32(GT911_REG_STATUS >> 8, 0x81);
	T_EQ_U32(GT911_REG_STATUS & 0xff, 0x4e);
	T_EQ_U32(GT911_REG_ESD_CHECK >> 8, 0x80);
	T_EQ_U32(GT911_REG_ESD_CHECK & 0xff, 0x41);
	T_EQ_U32(GT911_ESD_ARMED, 0xaa);
	T_EQ_U32(GT911_CFG_FIRST >> 8, 0x80);
	T_EQ_U32(GT911_CFG_FIRST & 0xff, 0x47);

	/* 0x8140..0x814d, the ID block before the status byte. */
	T_EQ_U32(GT911_REG_PRODUCT_ID + GT911_ID_LEN, GT911_REG_STATUS);
	T_EQ_U32(GT911_CFG_LEN, 184);
	T_EQ_U32(GT911_REG_CFG_CHKSUM, GT911_CFG_LAST + 1);
	T_EQ_U32(GT911_REG_CFG_FRESH, GT911_CFG_LAST + 2);
	/* A configuration read: the block, its checksum and the flag. */
	T_EQ_U32(GT911_REG_CFG_FRESH - GT911_CFG_FIRST + 1, 186);
	T_EQ_U32(GT911_REG_POINT, GT911_REG_STATUS + 1);
	/* Status and all points in one read. */
	T_EQ_U32(GT911_REPORT_LEN, 41);
}

static void
test_checksum_vectors(void)
{
	static const struct {
		uint8_t version;
		uint16_t x_max, y_max;
		uint8_t touch_num, sw1;
		uint8_t want;
	} v[] = {
		{ 'A', 0, 0, 0, 0x00, 0xbf },
		{ 'A', 800, 480, 5, GT911_SW1_INT_FALLING, 0xb5 },
		{ 'A', 800, 480, 2, GT911_SW1_INT_FALLING, 0xb8 },
		{ 'A', 1024, 600, 5, GT911_SW1_INT_RISING, 0x5c },
		{ 'A', 800, 480, 5,
		    GT911_SW1_Y2Y | GT911_SW1_X2X | GT911_SW1_X2Y |
			GT911_SW1_INT_FALLING,
		    0xed },
	};
	uint8_t cfg[GT911_CFG_LEN];
	size_t i;

	for (i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
		make_cfg(cfg, v[i].version, v[i].x_max, v[i].y_max,
		    v[i].touch_num, v[i].sw1);
		if (!T_EQ_U32(gt911_cfg_checksum(cfg), v[i].want))
			t_diag("vector %zu", i);
	}

	/* The 800x480 block as written: version, X max, Y max, points. */
	make_cfg(cfg, 'A', 800, 480, 5, GT911_SW1_INT_FALLING);
	T_EQ_BYTES(cfg,
	    ((const uint8_t[]) { 0x41, 0x20, 0x03, 0xe0, 0x01, 0x05, 0x01 }),
	    7);

	for (i = 0; i < GT911_CFG_LEN; i++)
		cfg[i] = i & 0xff;
	T_EQ_U32(gt911_cfg_checksum(cfg), 0x3c);
}

/* Each block and its checksum add up to 0 modulo 256, over random data. */
static void
test_checksum_sum_zero(void)
{
	uint8_t cfg[GT911_CFG_LEN];
	uint32_t seed, sum;
	size_t i, k;

	seed = 1;
	for (k = 0; k < 200; k++) {
		sum = 0;
		for (i = 0; i < GT911_CFG_LEN; i++) {
			seed = seed * 1103515245u + 12345u;
			cfg[i] = seed >> 24;
			sum += cfg[i];
		}
		sum += gt911_cfg_checksum(cfg);
		if (!T_EQ_U32(sum & 0xff, 0)) {
			t_diag("block %zu", k);
			return;
		}
	}
}

static void
test_parse_not_ready(void)
{
	uint8_t raw[GT911_REPORT_LEN];
	struct gt911_report rep;

	memset(raw, 0, sizeof(raw));
	memset(&rep, 0xff, sizeof(rep));
	T_EQ_U32(gt911_parse_report(raw, 5, &rep), 0);
	T_ASSERT(!rep.ready);
	T_ASSERT(!rep.large);
	T_EQ_U32(rep.n, 0);

	/* Without the ready bit, the count and the points mean nothing. */
	raw[0] = GT911_STATUS_LARGE | 2;
	put_point(raw + 1, 0, 10, 20, 16);
	T_EQ_U32(gt911_parse_report(raw, 5, &rep), 0);
	T_ASSERT(!rep.ready);
	T_ASSERT(!rep.large);
	T_EQ_U32(rep.n, 0);
}

static void
test_parse_no_points(void)
{
	uint8_t raw[GT911_REPORT_LEN];
	struct gt911_report rep;

	memset(raw, 0, sizeof(raw));
	raw[0] = 0x80;
	T_EQ_U32(gt911_parse_report(raw, 5, &rep), 0);
	T_ASSERT(rep.ready);
	T_ASSERT(!rep.large);
	T_EQ_U32(rep.n, 0);
}

static void
test_parse_one_point(void)
{
	static const uint8_t head[] = { 0x81, 0x00, 0x90, 0x01, 0xf0, 0x00,
		0x20, 0x00, 0x00 };
	uint8_t raw[GT911_REPORT_LEN];
	struct gt911_report rep;

	memset(raw, 0, sizeof(raw));
	memcpy(raw, head, sizeof(head));
	T_EQ_U32(gt911_parse_report(raw, 5, &rep), 0);
	T_ASSERT(rep.ready);
	T_EQ_U32(rep.n, 1);
	point_is(&rep.pt[0], 0, 400, 240, 32);
}

static void
test_parse_two_points(void)
{
	static const uint8_t head[] = { 0x82, 0x00, 0x0a, 0x00, 0x14, 0x00,
		0x10, 0x00, 0x00, 0x01, 0x16, 0x03, 0xd6, 0x01, 0x12, 0x00,
		0x00 };
	uint8_t raw[GT911_REPORT_LEN];
	struct gt911_report rep;

	memset(raw, 0, sizeof(raw));
	memcpy(raw, head, sizeof(head));
	T_EQ_U32(gt911_parse_report(raw, 5, &rep), 0);
	T_ASSERT(rep.ready);
	T_EQ_U32(rep.n, 2);
	point_is(&rep.pt[0], 0, 10, 20, 16);
	point_is(&rep.pt[1], 1, 790, 470, 18);
}

/* Five points, track IDs in falling order: the chip's order is kept. */
static void
test_parse_five_points(void)
{
	static const uint8_t head[] = { 0x85, 0x04, 0x32, 0x00, 0x1e, 0x00,
		0x14, 0x00, 0x00, 0x03, 0x96, 0x00, 0x5a, 0x00, 0x15, 0x00,
		0x00 };
	uint8_t raw[GT911_REPORT_LEN];
	struct gt911_report rep;
	uint8_t i;

	memset(raw, 0, sizeof(raw));
	raw[0] = 0x85;
	for (i = 0; i < 5; i++)
		put_point(raw + 1 + i * GT911_POINT_LEN, 4 - i, 100 * i + 50,
		    60 * i + 30, 20 + i);
	T_EQ_BYTES(raw, head, sizeof(head));

	T_EQ_U32(gt911_parse_report(raw, 5, &rep), 0);
	T_ASSERT(rep.ready);
	T_EQ_U32(rep.n, 5);
	point_is(&rep.pt[0], 4, 50, 30, 20);
	point_is(&rep.pt[1], 3, 150, 90, 21);
	point_is(&rep.pt[2], 2, 250, 150, 22);
	point_is(&rep.pt[3], 1, 350, 210, 23);
	point_is(&rep.pt[4], 0, 450, 270, 24);
}

static void
test_parse_large(void)
{
	static const uint8_t head[] = { 0xc1, 0x02, 0x2c, 0x01, 0xc8, 0x00,
		0x2c, 0x01, 0x00 };
	uint8_t raw[GT911_REPORT_LEN];
	struct gt911_report rep;

	memset(raw, 0, sizeof(raw));
	memcpy(raw, head, sizeof(head));
	T_EQ_U32(gt911_parse_report(raw, 5, &rep), 0);
	T_ASSERT(rep.ready);
	T_ASSERT(rep.large);
	T_EQ_U32(rep.n, 1);
	point_is(&rep.pt[0], 2, 300, 200, 300);
}

/* The touch-key bit does not change how the points are read. */
static void
test_parse_key_bit(void)
{
	uint8_t raw[GT911_REPORT_LEN];
	struct gt911_report rep;

	memset(raw, 0, sizeof(raw));
	raw[0] = GT911_STATUS_READY | GT911_STATUS_KEY | 1;
	put_point(raw + 1, 3, 1, 2, 3);
	T_EQ_U32(gt911_parse_report(raw, 5, &rep), 0);
	T_ASSERT(rep.ready);
	T_EQ_U32(rep.n, 1);
	point_is(&rep.pt[0], 3, 1, 2, 3);
}

/* A count of 7 cannot be right: the chip reports at most 5 points. */
static void
test_parse_count_7(void)
{
	uint8_t raw[GT911_REPORT_LEN];
	struct gt911_report rep;
	uint8_t i;

	memset(raw, 0, sizeof(raw));
	raw[0] = 0x87;
	for (i = 0; i < 5; i++)
		put_point(raw + 1 + i * GT911_POINT_LEN, i, i, i, 1);
	T_EQ_U32(gt911_parse_report(raw, 5, &rep), EBADMSG);
	T_ASSERT(rep.ready);
	T_EQ_U32(rep.n, 0);

	/* max above 5 does not let it through. */
	T_EQ_U32(gt911_parse_report(raw, 9, &rep), EBADMSG);
	T_EQ_U32(rep.n, 0);
}

/* The count is checked against the number of points the chip is set to. */
static void
test_parse_count_above_max(void)
{
	uint8_t raw[GT911_REPORT_LEN];
	struct gt911_report rep;

	memset(raw, 0, sizeof(raw));
	raw[0] = 0x82;
	put_point(raw + 1, 0, 10, 20, 16);
	put_point(raw + 1 + GT911_POINT_LEN, 1, 790, 470, 18);
	T_EQ_U32(gt911_parse_report(raw, 1, &rep), EBADMSG);
	T_ASSERT(rep.ready);
	T_EQ_U32(rep.n, 0);
	T_EQ_U32(gt911_parse_report(raw, 2, &rep), 0);
	T_EQ_U32(rep.n, 2);

	raw[0] = 0x81;
	T_EQ_U32(gt911_parse_report(raw, 0, &rep), EBADMSG);
	raw[0] = 0x80;
	T_EQ_U32(gt911_parse_report(raw, 0, &rep), 0);
	T_ASSERT(rep.ready);
}

/*
 * A read sized for max points is enough: the parser reads no further. The
 * buffer is exactly that long, so the sanitizers catch an overrun.
 */
static void
test_parse_short_buffer(void)
{
	struct gt911_report rep;
	uint8_t *raw;
	size_t len;

	len = 1 + 2 * GT911_POINT_LEN;
	raw = malloc(len);
	if (!T_ASSERT(raw != NULL))
		return;
	memset(raw, 0, len);
	raw[0] = 0x82;
	put_point(raw + 1, 0, 10, 20, 16);
	put_point(raw + 1 + GT911_POINT_LEN, 1, 790, 470, 18);
	T_EQ_U32(gt911_parse_report(raw, 2, &rep), 0);
	T_EQ_U32(rep.n, 2);
	point_is(&rep.pt[1], 1, 790, 470, 18);

	raw[0] = 0x83;
	T_EQ_U32(gt911_parse_report(raw, 2, &rep), EBADMSG);
	free(raw);
}

static const struct t_case cases[] = {
	T_CASE(test_register_layout),
	T_CASE(test_checksum_vectors),
	T_CASE(test_checksum_sum_zero),
	T_CASE(test_parse_not_ready),
	T_CASE(test_parse_no_points),
	T_CASE(test_parse_one_point),
	T_CASE(test_parse_two_points),
	T_CASE(test_parse_five_points),
	T_CASE(test_parse_large),
	T_CASE(test_parse_key_bit),
	T_CASE(test_parse_count_7),
	T_CASE(test_parse_count_above_max),
	T_CASE(test_parse_short_buffer),
};

int
main(void)
{
	return (t_main(cases, T_NCASES(cases)));
}
