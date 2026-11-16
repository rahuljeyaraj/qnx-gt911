/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The simulated GT911 behind the protocol layer's bus operations. See
 * gt911_simdev.h. All functions run on the event thread, or on mtouch's
 * thread at init before the event thread exists.
 */

#include <string.h>

#include "gt911_simdev.h"

static int simdev_xfer(void *arg, uint8_t addr, const uint8_t *w, size_t wlen,
    uint8_t *r, size_t rlen);
static int simdev_int_pin(void *arg, enum gt911_pin state);
static int simdev_rst_pin(void *arg, bool assert);
static void simdev_delay_us(void *arg, uint32_t us);

const struct gt911_bus_ops gt911_simdev_bus_ops = {
	.xfer = simdev_xfer,
	.int_pin = simdev_int_pin,
	.rst_pin = simdev_rst_pin,
	.delay_us = simdev_delay_us,
};

/*
 * Moves the sim clock up to the host clock. The sim clock never goes
 * back: after a wait it may be ahead, and then stays put until the host
 * clock catches up.
 */
static void
sync_clock(struct gt911_simdev *sd)
{
	uint64_t d, t;

	t = sd->h.now_us(sd->h.arg) - sd->start_us;
	while (sd->sim.now_us < t) {
		d = t - sd->sim.now_us;
		sim_delay_us(&sd->sim,
		    d > UINT32_MAX ? UINT32_MAX : (uint32_t)d);
	}
}

/*
 * Turns the simulator's new INT pulses into INT events, one each, while
 * INT is armed. Pulses while it is not armed are dropped, as rpi_gpio
 * drops edges on a pin with no event.
 */
static void
pass_edges(struct gt911_simdev *sd)
{
	uint32_t n;

	n = sd->sim.cnt.int_edges - sd->edges;
	sd->edges = sd->sim.cnt.int_edges;
	if (!sd->armed)
		return;
	while (n-- > 0)
		sd->h.int_event(sd->h.arg);
}

/*
 * Sets up the simulated chip, held in reset as on the Pi at boot, with
 * the sim clock at 0 now.
 */
void
gt911_simdev_init(struct gt911_simdev *sd, const struct gt911_simdev_hooks *h)
{
	memset(sd, 0, sizeof(*sd));
	sd->h = *h;
	sim_init(&sd->sim);
	sd->start_us = sd->h.now_us(sd->h.arg);
}

/*
 * Parses the scenario in the len bytes of text and starts playing it now:
 * lines due at once run here, so a scenario that starts with "0 mute"
 * has the panel unplugged before the driver first talks to it. Returns 0,
 * or the error of sim_script_parse() with the bad line's number in
 * *bad_line; the scenario playing before is then kept.
 */
int
gt911_simdev_script(struct gt911_simdev *sd, const char *text, size_t len,
    size_t *bad_line)
{
	struct sim_script sc;
	int error;

	if ((error = sim_script_parse(&sc, text, len, bad_line)) != 0)
		return (error);
	sync_clock(sd);
	sd->script = sc;
	sim_script_start(&sd->script, &sd->sim);
	(void)sim_script_run(&sd->script, &sd->sim);
	return (0);
}

/*
 * Parses control lines (the scenario format) and starts playing them now,
 * next to the scenario. They replace the control lines before them,
 * whose mute or stuck period ends here. Returns as gt911_simdev_script().
 */
int
gt911_simdev_ctl(struct gt911_simdev *sd, const char *text, size_t len,
    size_t *bad_line)
{
	struct sim_script sc;
	int error;

	if ((error = sim_script_parse(&sc, text, len, bad_line)) != 0)
		return (error);
	if (sd->ctl.muting)
		sim_fault_mute(&sd->sim, false);
	if (sd->ctl.sticking)
		sim_fault_int_stuck(&sd->sim, false);
	sync_clock(sd);
	sd->ctl = sc;
	sim_script_start(&sd->ctl, &sd->sim);
	return (0);
}

/* Starts or stops turning INT pulses into INT events. */
void
gt911_simdev_arm(struct gt911_simdev *sd, bool on)
{
	pass_edges(sd);
	sd->armed = on;
}

/*
 * One scan period of the chip, run from the SIMTICK timer: brings the sim
 * clock up to date, runs the scenario and control lines that are due,
 * lets the chip scan, and sends an INT event for each INT pulse.
 */
void
gt911_simdev_scan(struct gt911_simdev *sd)
{
	sync_clock(sd);
	(void)sim_script_run(&sd->script, &sd->sim);
	(void)sim_script_run(&sd->ctl, &sd->sim);
	sim_scan(&sd->sim);
	pass_edges(sd);
}

static int
simdev_xfer(void *arg, uint8_t addr, const uint8_t *w, size_t wlen, uint8_t *r,
    size_t rlen)
{
	struct gt911_simdev *sd = arg;

	sync_clock(sd);
	return (sim_xfer(&sd->sim, addr, w, wlen, r, rlen));
}

static int
simdev_int_pin(void *arg, enum gt911_pin state)
{
	struct gt911_simdev *sd = arg;

	sync_clock(sd);
	switch (state) {
	case GT911_PIN_LOW:
		sim_int_pin(&sd->sim, SIM_PIN_LOW);
		break;
	case GT911_PIN_HIGH:
		sim_int_pin(&sd->sim, SIM_PIN_HIGH);
		break;
	case GT911_PIN_INPUT:
		sim_int_pin(&sd->sim, SIM_PIN_INPUT);
		break;
	}
	return (0);
}

static int
simdev_rst_pin(void *arg, bool assert)
{
	struct gt911_simdev *sd = arg;

	sync_clock(sd);
	sim_rst_pin(&sd->sim, assert);
	return (0);
}

/*
 * Waits on the host clock, then makes sure the sim clock moved at least
 * us, so a wait the driver makes always counts in full against the
 * minimum times the simulator checks.
 */
static void
simdev_delay_us(void *arg, uint32_t us)
{
	struct gt911_simdev *sd = arg;
	uint64_t want;

	want = sd->sim.now_us + us;
	sd->h.sleep_us(sd->h.arg, us);
	sync_clock(sd);
	if (sd->sim.now_us < want)
		sim_delay_us(&sd->sim, (uint32_t)(want - sd->sim.now_us));
}
