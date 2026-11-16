/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Contact tracking. A slot that is released stays in the table, marked
 * up, until the next update or release, so the packet built after the
 * release still shows that finger lifting. Only then is the slot free for
 * a new track ID. All functions run on the caller's thread.
 */

#include <string.h>

#include "gt911_contacts.h"

/*
 * Sets up c with nslots slots (clamped to 1..GT911_MAX_POINTS), all free.
 */
void
gt911_contacts_init(struct gt911_contacts *c, uint8_t nslots,
    const struct gt911_xform *xf)
{
	memset(c, 0, sizeof(*c));
	if (nslots == 0 || nslots > GT911_MAX_POINTS)
		nslots = GT911_MAX_POINTS;
	c->nslots = nslots;
	c->xf = *xf;
}

/* Frees the slots released in the last update. */
static void
free_released(struct gt911_contacts *c)
{
	uint8_t i;

	for (i = 0; i < c->nslots; i++)
		if (c->slot[i].used && !c->slot[i].down)
			c->slot[i].used = false;
}

static struct gt911_slot *
slot_for(struct gt911_contacts *c, uint8_t id)
{
	uint8_t i;

	for (i = 0; i < c->nslots; i++)
		if (c->slot[i].used && c->slot[i].id == id)
			return (&c->slot[i]);
	for (i = 0; i < c->nslots; i++) {
		if (!c->slot[i].used) {
			c->slot[i].used = true;
			c->slot[i].down = true;
			c->slot[i].id = id;
			return (&c->slot[i]);
		}
	}
	return (NULL);
}

/*
 * Applies one good report (rep->ready set, as gt911_read_report() returns
 * it with 0): a known track ID keeps its slot and moves; a new one takes
 * the lowest free slot, or is dropped and counted in slot_full; a slot
 * whose ID is not in the report is released at its last position. A
 * report that is not ready changes nothing.
 */
void
gt911_contacts_update(struct gt911_contacts *c, const struct gt911_report *rep)
{
	bool seen[GT911_MAX_POINTS];
	struct gt911_slot *s;
	uint8_t i;

	if (!rep->ready)
		return;
	free_released(c);
	memset(seen, 0, sizeof(seen));
	for (i = 0; i < rep->n; i++) {
		if ((s = slot_for(c, rep->pt[i].id)) == NULL) {
			c->slot_full++;
			continue;
		}
		gt911_xform(&c->xf, rep->pt[i].x, rep->pt[i].y, &s->x, &s->y);
		seen[s - c->slot] = true;
	}
	for (i = 0; i < c->nslots; i++)
		if (c->slot[i].used && !seen[i])
			c->slot[i].down = false;
}

/*
 * Releases every finger that is down, so that no contact stays down in
 * Screen when reports stop: on a fault and when the driver stops.
 */
void
gt911_contacts_release_all(struct gt911_contacts *c)
{
	uint8_t i;

	free_released(c);
	for (i = 0; i < c->nslots; i++)
		c->slot[i].down = false;
}

/* Returns the number of slots that are down. */
uint8_t
gt911_contacts_down(const struct gt911_contacts *c)
{
	uint8_t i, n;

	n = 0;
	for (i = 0; i < c->nslots; i++)
		if (c->slot[i].used && c->slot[i].down)
			n++;
	return (n);
}

/*
 * Maps a point from chip coordinates to what the driver reports: clamped
 * to the chip's resolution, then X and Y swapped if asked, then each axis
 * inverted if asked, within that axis's range after the swap. An axis
 * whose resolution is 0 (unknown) is neither clamped nor inverted.
 */
void
gt911_xform(const struct gt911_xform *xf, uint16_t x, uint16_t y, uint16_t *ox,
    uint16_t *oy)
{
	uint16_t h, t, w;

	w = xf->x_max;
	h = xf->y_max;
	if (w != 0 && x >= w)
		x = w - 1;
	if (h != 0 && y >= h)
		y = h - 1;
	if (xf->swap_xy) {
		t = x;
		x = y;
		y = t;
		t = w;
		w = h;
		h = t;
	}
	if (xf->invert_x && w != 0)
		x = w - 1 - x;
	if (xf->invert_y && h != 0)
		y = h - 1 - y;
	*ox = x;
	*oy = y;
}

/* Returns the reported width and height: the resolution after the swap. */
void
gt911_xform_size(const struct gt911_xform *xf, uint16_t *w, uint16_t *h)
{
	*w = xf->swap_xy ? xf->y_max : xf->x_max;
	*h = xf->swap_xy ? xf->x_max : xf->y_max;
}
