/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The simulated GT911 as the plug-in's touch controller, in a build with
 * SIM=1. The protocol layer's bus operations go to a struct gt911_sim
 * instead of the I2C and GPIO drivers; the simulator's clock follows the
 * host's; a scenario script and control lines move its fingers and
 * inject faults; and its INT pulses reach the event thread the way an
 * INT edge from rpi_gpio does.
 *
 * Portable C99. The host supplies the clock, the sleep and the INT
 * event as hooks, so the host tests run this code on a clock of their
 * own. Not thread-safe: the event thread calls it.
 */

#ifndef GT911_SIMDEV_H
#define GT911_SIMDEV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gt911.h"
#include "gt911_script.h"
#include "gt911_sim.h"

/* What the host provides. Each function gets arg. */
struct gt911_simdev_hooks {
	uint64_t (*now_us)(void *arg);		  /* a monotonic clock */
	void (*sleep_us)(void *arg, uint32_t us); /* waits at least us */
	void (*int_event)(void *arg); /* one INT event for the event thread */
	void *arg;
};

struct gt911_simdev {
	struct gt911_sim sim;
	struct sim_script script; /* played from gt911_simdev_script() on */
	struct sim_script ctl;	  /* the last control lines */
	struct gt911_simdev_hooks h;
	uint64_t start_us; /* host clock when the sim clock was 0 */
	uint32_t edges;	   /* sim INT pulses already handled */
	bool armed;	   /* INT pulses become INT events */
};

/*
 * The bus operations for the protocol layer. Their argument is the
 * struct gt911_simdev.
 */
extern const struct gt911_bus_ops gt911_simdev_bus_ops;

void gt911_simdev_init(struct gt911_simdev *sd,
    const struct gt911_simdev_hooks *h);
int gt911_simdev_script(struct gt911_simdev *sd, const char *text, size_t len,
    size_t *bad_line);
int gt911_simdev_ctl(struct gt911_simdev *sd, const char *text, size_t len,
    size_t *bad_line);
void gt911_simdev_arm(struct gt911_simdev *sd, bool on);
void gt911_simdev_scan(struct gt911_simdev *sd);

#endif /* GT911_SIMDEV_H */
