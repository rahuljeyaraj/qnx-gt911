/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/* Tests for the contact tracking and transform in gt911_contacts.c. */

#include <stdarg.h>
#include <string.h>

#include "gt911_contacts.h"
#include "t.h"

static struct gt911_contacts c;

static void
setup(uint8_t nslots)
{
	struct gt911_xform xf = { 800, 480, false, false, false };

	gt911_contacts_init(&c, nslots, &xf);
}

/*
 * Builds a ready report with n points from the variable arguments: id, x,
 * y for each point.
 */
static struct gt911_report
report(unsigned int n, ...)
{
	struct gt911_report rep;
	va_list ap;
	unsigned int i;

	memset(&rep, 0, sizeof(rep));
	rep.ready = true;
	rep.n = (uint8_t)n;
	va_start(ap, n);
	for (i = 0; i < n; i++) {
		rep.pt[i].id = (uint8_t)va_arg(ap, unsigned int);
		rep.pt[i].x = (uint16_t)va_arg(ap, unsigned int);
		rep.pt[i].y = (uint16_t)va_arg(ap, unsigned int);
	}
	va_end(ap);
	return (rep);
}

static void
update(struct gt911_report rep)
{
	gt911_contacts_update(&c, &rep);
}

static bool
slot_is(uint8_t i, bool used, bool down, uint8_t id, uint16_t x, uint16_t y)
{
	const struct gt911_slot *s = &c.slot[i];
	bool ok;

	ok = T_EQ_U32(s->used, used);
	if (!used)
		return (ok);
	ok &= T_EQ_U32(s->down, down);
	ok &= T_EQ_U32(s->id, id);
	ok &= T_EQ_U32(s->x, x);
	ok &= T_EQ_U32(s->y, y);
	if (!ok)
		t_diag("slot %u", i);
	return (ok);
}

static void
test_one_finger(void)
{
	setup(5);
	update(report(1, 7, 10, 20));
	slot_is(0, true, true, 7, 10, 20);
	T_EQ_U32(gt911_contacts_down(&c), 1);
	update(report(1, 7, 30, 40));
	slot_is(0, true, true, 7, 30, 40);

	/* Lifted: reported up once at the last position, then freed. */
	update(report(0));
	slot_is(0, true, false, 7, 30, 40);
	T_EQ_U32(gt911_contacts_down(&c), 0);
	update(report(0));
	slot_is(0, false, false, 0, 0, 0);
}

static void
test_ids_out_of_order(void)
{
	setup(5);
	update(report(2, 3, 1, 1, 1, 2, 2));
	slot_is(0, true, true, 3, 1, 1);
	slot_is(1, true, true, 1, 2, 2);
	update(report(2, 1, 4, 4, 3, 5, 5));
	slot_is(0, true, true, 3, 5, 5);
	slot_is(1, true, true, 1, 4, 4);
}

static void
test_one_of_two_lifts(void)
{
	setup(5);
	update(report(2, 0, 1, 1, 1, 2, 2));
	update(report(1, 1, 3, 3));
	slot_is(0, true, false, 0, 1, 1);
	slot_is(1, true, true, 1, 3, 3);
	T_EQ_U32(gt911_contacts_down(&c), 1);
}

/* A slot released in this update is not given to a new ID before the next. */
static void
test_slot_reuse(void)
{
	setup(5);
	update(report(2, 0, 1, 1, 1, 2, 2));
	update(report(2, 1, 2, 2, 2, 3, 3));
	slot_is(0, true, false, 0, 1, 1);
	slot_is(1, true, true, 1, 2, 2);
	slot_is(2, true, true, 2, 3, 3);
	update(report(2, 1, 2, 2, 2, 3, 3));
	slot_is(0, false, false, 0, 0, 0);
	update(report(3, 1, 2, 2, 2, 3, 3, 5, 4, 4));
	slot_is(0, true, true, 5, 4, 4);
}

static void
test_five_fingers(void)
{
	uint8_t i;

	setup(5);
	update(report(5, 10, 0, 0, 11, 1, 1, 12, 2, 2, 13, 3, 3, 14, 4, 4));
	for (i = 0; i < 5; i++)
		slot_is(i, true, true, 10 + i, i, i);
	T_EQ_U32(gt911_contacts_down(&c), 5);
	T_EQ_U32(c.slot_full, 0);
}

static void
test_slot_full(void)
{
	setup(5);
	update(report(5, 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 4));
	/* ID 4 lifts and ID 5 arrives: slot 4 is still showing the lift. */
	update(report(5, 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 5, 5, 5));
	T_EQ_U32(c.slot_full, 1);
	slot_is(4, true, false, 4, 4, 4);
	update(report(5, 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 5, 5, 5));
	slot_is(4, true, true, 5, 5, 5);

	setup(2);
	update(report(3, 0, 0, 0, 1, 1, 1, 2, 2, 2));
	T_EQ_U32(c.slot_full, 1);
	T_EQ_U32(gt911_contacts_down(&c), 2);
}

static void
test_release_all(void)
{
	setup(5);
	update(report(2, 0, 1, 1, 1, 2, 2));
	gt911_contacts_release_all(&c);
	slot_is(0, true, false, 0, 1, 1);
	slot_is(1, true, false, 1, 2, 2);
	T_EQ_U32(gt911_contacts_down(&c), 0);

	/* A second call does not show the same lifts again. */
	gt911_contacts_release_all(&c);
	slot_is(0, false, false, 0, 0, 0);
	slot_is(1, false, false, 0, 0, 0);
}

static void
test_not_ready(void)
{
	struct gt911_report rep;

	setup(5);
	update(report(1, 0, 1, 1));
	memset(&rep, 0, sizeof(rep));
	gt911_contacts_update(&c, &rep);
	slot_is(0, true, true, 0, 1, 1);
}

static void
test_nslots_clamped(void)
{
	setup(0);
	T_EQ_U32(c.nslots, 5);
	setup(9);
	T_EQ_U32(c.nslots, 5);
}

static void
test_transform_vectors(void)
{
	static const struct {
		bool swap, inv_x, inv_y;
		uint16_t x, y, ox, oy;
	} v[] = {
		{ false, false, false, 10, 20, 10, 20 },
		{ true, false, false, 10, 20, 20, 10 },
		{ false, true, false, 10, 20, 789, 20 },
		{ false, false, true, 10, 20, 10, 459 },
		{ true, true, false, 10, 20, 459, 10 },
		{ false, true, false, 799, 479, 0, 479 },
		{ false, false, false, 800, 480, 799, 479 },
		{ false, false, false, 65535, 65535, 799, 479 },
		{ true, true, true, 0, 0, 479, 799 },
	};
	struct gt911_xform xf = { 800, 480, false, false, false };
	uint16_t ox, oy;
	size_t i;

	for (i = 0; i < T_NCASES(v); i++) {
		xf.swap_xy = v[i].swap;
		xf.invert_x = v[i].inv_x;
		xf.invert_y = v[i].inv_y;
		gt911_xform(&xf, v[i].x, v[i].y, &ox, &oy);
		if (!T_EQ_U32(ox, v[i].ox) || !T_EQ_U32(oy, v[i].oy))
			t_diag("vector %zu", i);
	}
}

static void
test_transform_unknown_size(void)
{
	struct gt911_xform xf = { 0, 0, true, true, true };
	uint16_t ox, oy;

	gt911_xform(&xf, 1000, 2000, &ox, &oy);
	T_EQ_U32(ox, 2000);
	T_EQ_U32(oy, 1000);
}

static void
test_transform_size(void)
{
	struct gt911_xform xf = { 800, 480, false, false, false };
	uint16_t w, h;

	gt911_xform_size(&xf, &w, &h);
	T_EQ_U32(w, 800);
	T_EQ_U32(h, 480);
	xf.swap_xy = true;
	gt911_xform_size(&xf, &w, &h);
	T_EQ_U32(w, 480);
	T_EQ_U32(h, 800);
}

/* Slots hold transformed positions. */
static void
test_slot_transformed(void)
{
	struct gt911_xform xf = { 800, 480, true, true, false };

	gt911_contacts_init(&c, 5, &xf);
	update(report(1, 0, 10, 20));
	slot_is(0, true, true, 0, 459, 10);
}

static const struct t_case cases[] = {
	T_CASE(test_one_finger),
	T_CASE(test_ids_out_of_order),
	T_CASE(test_one_of_two_lifts),
	T_CASE(test_slot_reuse),
	T_CASE(test_five_fingers),
	T_CASE(test_slot_full),
	T_CASE(test_release_all),
	T_CASE(test_not_ready),
	T_CASE(test_nslots_clamped),
	T_CASE(test_transform_vectors),
	T_CASE(test_transform_unknown_size),
	T_CASE(test_transform_size),
	T_CASE(test_slot_transformed),
};

int
main(void)
{
	return (t_main(cases, T_NCASES(cases)));
}
