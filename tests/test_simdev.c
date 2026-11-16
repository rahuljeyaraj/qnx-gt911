/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Tests for the SIM backend (gt911_simdev.c) on a fake host clock: the
 * protocol layer starts the simulated chip through it without breaking
 * a minimum time, the sim clock follows the host clock, scenario and
 * control lines reach the driver as reports, and INT pulses become INT
 * events only while INT is armed. The example scenario in config/ is
 * played through the contact slots, as the plug-in does.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "gt911.h"
#include "gt911_contacts.h"
#include "gt911_simdev.h"
#include "t.h"

/* Relative to tests/, where make runs the tests. */
#define EXAMPLE_SCRIPT "../config/sim.script.example"

/* The scan period the plug-in uses, in microseconds. */
#define SCAN_US 10000

static struct gt911_simdev sd;
static struct gt911 dev;
static struct gt911_info info;

static uint64_t host_us;    /* the fake host clock */
static bool sleep_moves;    /* sleeps move the host clock */
static uint32_t int_events; /* INT events not handled yet */

static uint64_t
h_now_us(void *arg)
{
	(void)arg;
	return (host_us);
}

static void
h_sleep_us(void *arg, uint32_t us)
{
	(void)arg;
	if (sleep_moves)
		host_us += us;
}

static void
h_int_event(void *arg)
{
	(void)arg;
	int_events++;
}

static const struct gt911_simdev_hooks hooks = {
	.now_us = h_now_us,
	.sleep_us = h_sleep_us,
	.int_event = h_int_event,
	.arg = NULL,
};

/* Sets up the backend with the host clock at start_us. */
static void
setup(uint64_t start_us)
{
	host_us = start_us;
	sleep_moves = true;
	int_events = 0;
	gt911_simdev_init(&sd, &hooks);
}

/* Starts the chip through the protocol layer, as the plug-in does. */
static bool
start(void)
{
	struct gt911_cfg cfg = {
		.addr = GT911_ADDR_LOW,
		.int_mode = GT911_INT_MODE_KEEP,
	};

	return (
	    T_ASSERT(gt911_init(&dev, &gt911_simdev_bus_ops, &sd, &cfg) == 0) &&
	    T_ASSERT(gt911_reset(&dev) == 0) &&
	    T_ASSERT(gt911_probe(&dev, &info) == 0));
}

/*
 * Runs scan periods for ms milliseconds; reads one report per INT event,
 * as the event thread does, into reps (up to max). Returns the number of
 * ready reports read.
 */
static size_t
run(uint32_t ms, struct gt911_report *reps, size_t max)
{
	struct gt911_report rep;
	uint32_t t;
	size_t n;

	n = 0;
	for (t = 0; t < ms * 1000; t += SCAN_US) {
		host_us += SCAN_US;
		gt911_simdev_scan(&sd);
		while (int_events > 0) {
			int_events--;
			if (gt911_read_report(&dev, &rep) != 0 || !rep.ready)
				continue;
			if (n < max)
				reps[n] = rep;
			n++;
		}
	}
	return (n);
}

static int
script(const char *text)
{
	size_t bad;

	return (gt911_simdev_script(&sd, text, strlen(text), &bad));
}

static int
ctl(const char *text)
{
	size_t bad;

	return (gt911_simdev_ctl(&sd, text, strlen(text), &bad));
}

static void
test_start(void)
{
	setup(123456789);
	if (!start())
		return;
	T_ASSERT(strcmp(info.product, "911") == 0);
	T_EQ_U32(info.addr, GT911_ADDR_LOW);
	T_EQ_U32(info.x_max, 800);
	T_EQ_U32(info.y_max, 480);
	T_EQ_U32(info.touch_num, 5);
	T_EQ_U32(info.int_mode, GT911_SW1_INT_FALLING);
	T_EQ_U32(sd.sim.cnt.timing_violations, 0);
	T_EQ_U32(sd.sim.cnt.addr_undefined, 0);
	/* The sim clock counts from init, and the reset waited for real. */
	T_ASSERT(sd.sim.now_us == host_us - 123456789);
	T_ASSERT(sd.sim.now_us >= SIM_T_INT_LOW_US + SIM_T_CFG_WAIT_US);
}

/*
 * A host whose sleeps return early must not make the driver break a
 * minimum time; the sim clock then runs ahead and waits for the host.
 */
static void
test_short_sleep(void)
{
	uint64_t t;

	setup(0);
	sleep_moves = false;
	if (!start())
		return;
	T_EQ_U32(sd.sim.cnt.timing_violations, 0);
	t = sd.sim.now_us;
	T_ASSERT(t > host_us);
	host_us += 1000;
	gt911_simdev_scan(&sd);
	T_ASSERT(sd.sim.now_us == t);
	host_us = t + 5000;
	gt911_simdev_scan(&sd);
	T_ASSERT(sd.sim.now_us == t + 5000);
}

static void
test_tap(void)
{
	struct gt911_report r[16];
	size_t n;

	setup(0);
	if (!start())
		return;
	T_ASSERT(script("0 down 3 100 200\n50 up 3\n") == 0);
	gt911_simdev_arm(&sd, true);
	n = run(100, r, 16);
	if (!T_ASSERT(n >= 3 && n <= 16))
		return;
	T_EQ_U32(r[0].n, 1);
	T_EQ_U32(r[0].pt[0].id, 3);
	T_EQ_U32(r[0].pt[0].x, 100);
	T_EQ_U32(r[0].pt[0].y, 200);
	T_EQ_U32(r[n - 1].n, 0);
	T_EQ_U32(sd.sim.cnt.repulses, 0);
	T_EQ_U32(dev.cnt.xfer_errors, 0);
}

static void
test_two_fingers(void)
{
	struct gt911_report r[16];
	size_t i, n;
	bool two;

	setup(0);
	if (!start())
		return;
	T_ASSERT(script("0 down 0 100 100\n20 down 1 300 300\n"
			"20 move 1 310 300\n20 up 0\n20 up 1\n") == 0);
	gt911_simdev_arm(&sd, true);
	n = run(150, r, 16);
	two = false;
	for (i = 0; i < n && i < 16; i++)
		if (r[i].n == 2 && r[i].pt[1].x == 310)
			two = true;
	T_ASSERT(two);
	T_ASSERT(n > 0 && n <= 16 && r[n - 1].n == 0);
}

/* Pulses while INT is not armed are lost; armed again, new ones count. */
static void
test_disarmed(void)
{
	struct gt911_report r[4];

	setup(0);
	if (!start())
		return;
	T_ASSERT(script("0 down 0 10 10\n") == 0);
	T_EQ_U32(run(50, r, 4), 0);
	T_ASSERT(sd.sim.cnt.int_edges > 0);
	gt911_simdev_arm(&sd, true);
	T_EQ_U32(int_events, 0);
	T_ASSERT(run(20, r, 4) > 0);
	gt911_simdev_arm(&sd, false);
	T_EQ_U32(run(50, r, 4), 0);
}

static void
test_ctl(void)
{
	struct gt911_report r[4];
	size_t bad;

	setup(0);
	if (!start())
		return;
	gt911_simdev_arm(&sd, true);
	T_ASSERT(ctl("0 down 1 10 20\n") == 0);
	if (!T_ASSERT(run(10, r, 4) == 1))
		return;
	T_EQ_U32(r[0].pt[0].x, 10);
	T_EQ_U32(r[0].pt[0].y, 20);

	T_EQ_U32(gt911_simdev_ctl(&sd, "0 up 1\n0 up\n", 12, &bad), EINVAL);
	T_EQ_U32(bad, 2);
	T_EQ_U32(sd.ctl.n, 1);

	/* New lines end the mute period of the lines they replace. */
	T_ASSERT(ctl("0 mute 60000\n") == 0);
	run(10, r, 4);
	T_ASSERT(sd.sim.mute);
	T_ASSERT(ctl("0 up 1\n") == 0);
	T_ASSERT(!sd.sim.mute);
}

static void
test_ctl_with_script(void)
{
	struct gt911_report r[8];
	size_t n;

	setup(0);
	if (!start())
		return;
	T_ASSERT(script("0 down 0 100 100\n") == 0);
	T_ASSERT(ctl("10 down 1 200 200\n") == 0);
	gt911_simdev_arm(&sd, true);
	n = run(30, r, 8);
	T_ASSERT(n > 0 && n <= 8 && r[n - 1].n == 2);
}

static void
test_storm(void)
{
	setup(0);
	if (!start())
		return;
	gt911_simdev_arm(&sd, true);
	T_ASSERT(ctl("0 storm 7\n") == 0);
	host_us += SCAN_US;
	gt911_simdev_scan(&sd);
	T_EQ_U32(int_events, 7);
}

static void
test_bad_script_kept(void)
{
	size_t bad;

	setup(0);
	T_ASSERT(script("0 down 0 1 1\n") == 0);
	T_EQ_U32(gt911_simdev_script(&sd, "0 jump\n", 7, &bad), EINVAL);
	T_EQ_U32(bad, 1);
	T_EQ_U32(sd.script.n, 1);
}

/*
 * One loop of the example scenario, through the contact slots: each
 * finger is one touch and one release on its own slot, and the left
 * finger of the spread lifts while the right one stays down.
 */
static void
test_example_script(void)
{
	static char text[8192];
	struct gt911_contacts c;
	struct gt911_xform xf;
	struct gt911_report rep;
	uint32_t touches[GT911_MAX_POINTS], releases[GT911_MAX_POINTS];
	bool down[GT911_MAX_POINTS], lone_release;
	size_t bad, len;
	uint32_t t;
	FILE *f;
	int i;

	f = fopen(EXAMPLE_SCRIPT, "rb");
	if (!T_ASSERT(f != NULL))
		return;
	len = fread(text, 1, sizeof(text), f);
	fclose(f);
	if (!T_ASSERT(len > 0 && len < sizeof(text)))
		return;

	setup(0);
	if (!start())
		return;
	if (!T_ASSERT(gt911_simdev_script(&sd, text, len, &bad) == 0)) {
		t_diag("line %zu", bad);
		return;
	}
	memset(&xf, 0, sizeof(xf));
	xf.x_max = info.x_max;
	xf.y_max = info.y_max;
	gt911_contacts_init(&c, info.touch_num, &xf);
	memset(touches, 0, sizeof(touches));
	memset(releases, 0, sizeof(releases));
	memset(down, 0, sizeof(down));
	lone_release = false;
	gt911_simdev_arm(&sd, true);

	/* The loop line comes 1000 ms after the last lift. */
	for (t = 0; t < 3200; t += SCAN_US / 1000) {
		host_us += SCAN_US;
		gt911_simdev_scan(&sd);
		while (int_events > 0) {
			int_events--;
			if (gt911_read_report(&dev, &rep) != 0 || !rep.ready)
				continue;
			gt911_contacts_update(&c, &rep);
			for (i = 0; i < GT911_MAX_POINTS; i++) {
				if (c.slot[i].down && !down[i])
					touches[i]++;
				if (!c.slot[i].down && down[i]) {
					releases[i]++;
					if (gt911_contacts_down(&c) == 1)
						lone_release = true;
				}
				down[i] = c.slot[i].down;
			}
		}
	}
	T_EQ_U32(touches[0], 3);
	T_EQ_U32(releases[0], 3);
	T_EQ_U32(touches[1], 1);
	T_EQ_U32(releases[1], 1);
	T_EQ_U32(touches[2], 0);
	T_ASSERT(lone_release);
	T_EQ_U32(c.slot_full, 0);
	T_EQ_U32(sd.script.errors, 0);
}

int
main(void)
{
	static const struct t_case cases[] = {
		T_CASE(test_start),
		T_CASE(test_short_sleep),
		T_CASE(test_tap),
		T_CASE(test_two_fingers),
		T_CASE(test_disarmed),
		T_CASE(test_ctl),
		T_CASE(test_ctl_with_script),
		T_CASE(test_storm),
		T_CASE(test_bad_script_kept),
		T_CASE(test_example_script),
	};

	return (t_main(cases, T_NCASES(cases)));
}
