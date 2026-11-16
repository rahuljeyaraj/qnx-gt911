/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Contact tracking: maps the track IDs in GT911 reports to a fixed set of
 * slots, turns IDs that vanished into releases, and applies the mounting
 * transform. The slot number is the contact ID mtouch sees: small, stable
 * while the finger is down, and independent of the IDs the chip uses.
 * Portable C99, no I/O. Not thread-safe: one thread calls it.
 */

#ifndef GT911_CONTACTS_H
#define GT911_CONTACTS_H

#include <stdbool.h>
#include <stdint.h>

#include "gt911_report.h"

/* Mounting transform. */
struct gt911_xform {
	uint16_t x_max; /* chip X resolution; 0 = unknown */
	uint16_t y_max; /* chip Y resolution; 0 = unknown */
	bool swap_xy;
	bool invert_x; /* after the swap */
	bool invert_y; /* after the swap */
};

struct gt911_slot {
	bool used; /* holds a contact: down, or released in this update */
	bool down;
	uint8_t id; /* the chip's track ID */
	uint16_t x; /* after the transform */
	uint16_t y;
};

struct gt911_contacts {
	uint8_t nslots; /* 1..GT911_MAX_POINTS */
	struct gt911_xform xf;
	struct gt911_slot slot[GT911_MAX_POINTS];
	uint32_t slot_full; /* new IDs dropped: no free slot */
};

void gt911_contacts_init(struct gt911_contacts *c, uint8_t nslots,
    const struct gt911_xform *xf);
void gt911_contacts_update(struct gt911_contacts *c,
    const struct gt911_report *rep);
void gt911_contacts_release_all(struct gt911_contacts *c);
uint8_t gt911_contacts_down(const struct gt911_contacts *c);
void gt911_xform(const struct gt911_xform *xf, uint16_t x, uint16_t y,
    uint16_t *ox, uint16_t *oy);
void gt911_xform_size(const struct gt911_xform *xf, uint16_t *w, uint16_t *h);

#endif /* GT911_CONTACTS_H */
