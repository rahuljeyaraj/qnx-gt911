/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Tests for recovery. The first part checks the state machine
 * (gt911_state.c) transition by transition. The second runs the driver
 * core (gt911_core.c) against the simulated GT911 on a fake clock, the
 * way the plug-in's event thread does: a scan every 10 ms, one report
 * read per INT pulse, a tick every second, the poll timer while it runs.
 * Each fault of the simulator is injected while a finger is down, and
 * every test checks that no finger stays down while reports are not
 * read.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "gt911.h"
#include "gt911_contacts.h"
#include "gt911_core.h"
#include "gt911_report.h"
#include "gt911_simdev.h"
#include "gt911_state.h"
#include "t.h"

/* The plug-in's scan, tick and poll periods, in microseconds. */
#define SCAN_US 10000
#define TICK_US 1000000
#define POLL_US (GT911_POLL_MS * 1000)

/* A finger held still on the panel. */
#define HOLD "0 down 1 100 200\n"

/* Log lines kept per test. */
#define LOG_LINES 256

/* Part 1: the state machine. */

static struct gt911_sm sm;

/* A state machine in RUN. */
static void
sm_run(void)
{
	gt911_sm_init(&sm);
	(void)gt911_sm_event(&sm, GT911_EV_INIT_OK);
}

/* A state machine in POLL. */
static void
sm_poll(void)
{
	unsigned int i;

	sm_run();
	for (i = 0; i < GT911_SM_MISSED; i++)
		(void)gt911_sm_event(&sm, GT911_EV_INT_MISSED);
}

static void
test_sm_init(void)
{
	gt911_sm_init(&sm);
	T_EQ_U32(sm.state, GT911_ST_INIT);
	T_ASSERT(!gt911_sm_reading(&sm));
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_TICK), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_XFER_FAIL), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_PROBE_OK), 0);
	T_EQ_U32(sm.state, GT911_ST_INIT);

	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INIT_OK), 0);
	T_EQ_U32(sm.state, GT911_ST_RUN);
	T_ASSERT(gt911_sm_reading(&sm));
	T_EQ_U32(sm.cnt.recoveries, 0);
}

/* A chip that does not answer at init: RECOVERY, quiet from the start. */
static void
test_sm_init_fail(void)
{
	gt911_sm_init(&sm);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INIT_FAIL),
	    GT911_ACT_LOG | GT911_ACT_INT_OFF);
	T_EQ_U32(sm.state, GT911_ST_RECOVERY);
	T_ASSERT(sm.quiet);
	T_EQ_U32(sm.cnt.recoveries, 1);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_TICK), GT911_ACT_RESET_PROBE);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_PROBE_OK), GT911_ACT_LOG);
	T_EQ_U32(sm.state, GT911_ST_RUN);
	T_ASSERT(!sm.quiet);
}

static void
test_sm_fails(void)
{
	sm_run();
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_XFER_FAIL), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_XFER_FAIL), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_XFER_OK), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_XFER_FAIL), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_XFER_FAIL), 0);
	T_EQ_U32(sm.state, GT911_ST_RUN);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_XFER_FAIL),
	    GT911_ACT_LOG | GT911_ACT_RELEASE_ALL | GT911_ACT_INT_OFF);
	T_EQ_U32(sm.state, GT911_ST_RECOVERY);
	T_ASSERT(!sm.quiet);
	T_EQ_U32(sm.cnt.recoveries, 1);
}

/* Any good read clears the count: an empty one, a missed report. */
static void
test_sm_fails_cleared(void)
{
	static const enum gt911_event ok[] = {
		GT911_EV_XFER_OK,
		GT911_EV_ESD_OK,
		GT911_EV_INT_EMPTY,
		GT911_EV_INT_MISSED,
	};
	size_t i;

	for (i = 0; i < sizeof(ok) / sizeof(ok[0]); i++) {
		sm_run();
		(void)gt911_sm_event(&sm, GT911_EV_XFER_FAIL);
		(void)gt911_sm_event(&sm, GT911_EV_XFER_FAIL);
		(void)gt911_sm_event(&sm, ok[i]);
		(void)gt911_sm_event(&sm, GT911_EV_XFER_FAIL);
		if (!T_EQ_U32(sm.state, GT911_ST_RUN))
			t_diag("after event %zu", i);
	}
}

static void
test_sm_fails_in_poll(void)
{
	sm_poll();
	(void)gt911_sm_event(&sm, GT911_EV_XFER_FAIL);
	(void)gt911_sm_event(&sm, GT911_EV_XFER_FAIL);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_XFER_FAIL),
	    GT911_ACT_LOG | GT911_ACT_RELEASE_ALL | GT911_ACT_POLL_OFF |
		GT911_ACT_INT_OFF);
	T_EQ_U32(sm.state, GT911_ST_RECOVERY);
}

/* A failed ESD read is tried again at once, up to the limit. */
static void
test_sm_esd_fail(void)
{
	sm_run();
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_TICK), GT911_ACT_ESD_CHECK);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_ESD_FAIL), GT911_ACT_ESD_CHECK);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_ESD_FAIL), GT911_ACT_ESD_CHECK);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_ESD_FAIL),
	    GT911_ACT_LOG | GT911_ACT_RELEASE_ALL | GT911_ACT_INT_OFF);
	T_EQ_U32(sm.state, GT911_ST_RECOVERY);

	sm_run();
	(void)gt911_sm_event(&sm, GT911_EV_TICK);
	(void)gt911_sm_event(&sm, GT911_EV_ESD_FAIL);
	(void)gt911_sm_event(&sm, GT911_EV_ESD_FAIL);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_ESD_OK), GT911_ACT_WATCH);
	T_EQ_U32(sm.state, GT911_ST_RUN);
	T_EQ_U32(sm.fails, 0);
}

static void
test_sm_esd_reset(void)
{
	sm_run();
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_ESD_RESET),
	    GT911_ACT_LOG | GT911_ACT_RELEASE_ALL | GT911_ACT_REINIT);
	T_EQ_U32(sm.state, GT911_ST_REINIT);
	T_ASSERT(!gt911_sm_reading(&sm));
	T_EQ_U32(sm.cnt.reinits, 1);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_PROBE_OK), GT911_ACT_LOG);
	T_EQ_U32(sm.state, GT911_ST_RUN);

	sm_poll();
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_ESD_RESET),
	    GT911_ACT_LOG | GT911_ACT_RELEASE_ALL | GT911_ACT_POLL_OFF |
		GT911_ACT_REINIT);

	/* REINIT fails: RECOVERY, quiet since REINIT logged why. */
	sm_run();
	(void)gt911_sm_event(&sm, GT911_EV_ESD_RESET);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_PROBE_FAIL),
	    GT911_ACT_LOG | GT911_ACT_INT_OFF);
	T_EQ_U32(sm.state, GT911_ST_RECOVERY);
	T_ASSERT(sm.quiet);
	T_EQ_U32(sm.cnt.recoveries, 1);
}

static void
test_sm_recovery(void)
{
	sm_run();
	(void)gt911_sm_event(&sm, GT911_EV_XFER_FAIL);
	(void)gt911_sm_event(&sm, GT911_EV_XFER_FAIL);
	(void)gt911_sm_event(&sm, GT911_EV_XFER_FAIL);
	T_EQ_U32(sm.state, GT911_ST_RECOVERY);

	/* No reports, no ESD check: only the retry on each tick. */
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INT_SEEN), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INT_EMPTY), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_ESD_RESET), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_XFER_FAIL), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_TICK), GT911_ACT_RESET_PROBE);

	/* The first failed retry is logged, the rest are quiet. */
	T_ASSERT(!sm.quiet);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_PROBE_FAIL), 0);
	T_ASSERT(sm.quiet);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_TICK), GT911_ACT_RESET_PROBE);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_PROBE_FAIL), 0);
	T_EQ_U32(sm.state, GT911_ST_RECOVERY);
	T_EQ_U32(sm.cnt.recoveries, 1);

	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_PROBE_OK), GT911_ACT_LOG);
	T_EQ_U32(sm.state, GT911_ST_RUN);
	T_ASSERT(!sm.quiet);
	T_EQ_U32(sm.fails, 0);
}

static void
test_sm_storm(void)
{
	unsigned int i;

	sm_run();
	for (i = 0; i < GT911_SM_STORM; i++)
		T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INT_EMPTY), 0);
	T_EQ_U32(sm.state, GT911_ST_RUN);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INT_EMPTY),
	    GT911_ACT_LOG | GT911_ACT_RELEASE_ALL | GT911_ACT_INT_OFF);
	T_EQ_U32(sm.state, GT911_ST_RECOVERY);
	T_EQ_U32(sm.cnt.storms, 1);
	T_EQ_U32(sm.cnt.int_empty, GT911_SM_STORM + 1);

	/* The count starts again on every tick. */
	sm_run();
	for (i = 0; i < GT911_SM_STORM; i++)
		(void)gt911_sm_event(&sm, GT911_EV_INT_EMPTY);
	(void)gt911_sm_event(&sm, GT911_EV_TICK);
	for (i = 0; i < GT911_SM_STORM; i++)
		(void)gt911_sm_event(&sm, GT911_EV_INT_EMPTY);
	T_EQ_U32(sm.state, GT911_ST_RUN);

	/* While polling, empty reads are expected. */
	sm_poll();
	for (i = 0; i <= GT911_SM_STORM; i++)
		(void)gt911_sm_event(&sm, GT911_EV_INT_EMPTY);
	T_EQ_U32(sm.state, GT911_ST_POLL);
}

static void
test_sm_watch(void)
{
	sm_run();
	/* No INT pulse in the tick before: look for a missed report. */
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_TICK), GT911_ACT_ESD_CHECK);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_ESD_OK), GT911_ACT_WATCH);
	/* An INT pulse in the tick before: no need. */
	(void)gt911_sm_event(&sm, GT911_EV_INT_SEEN);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_TICK), GT911_ACT_ESD_CHECK);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_ESD_OK), 0);
	/* And again after a tick without one. */
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_TICK), GT911_ACT_ESD_CHECK);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_ESD_OK), GT911_ACT_WATCH);
}

static void
test_sm_missed(void)
{
	unsigned int i;

	sm_run();
	for (i = 1; i < GT911_SM_MISSED; i++)
		T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INT_MISSED), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INT_MISSED),
	    GT911_ACT_LOG | GT911_ACT_POLL_ON);
	T_EQ_U32(sm.state, GT911_ST_POLL);
	T_ASSERT(gt911_sm_reading(&sm));
	T_EQ_U32(sm.cnt.polls, 1);
	T_EQ_U32(sm.cnt.int_missed, GT911_SM_MISSED);

	/* No watch while polling. */
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_TICK), GT911_ACT_ESD_CHECK);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_ESD_OK), 0);

	/* The first INT pulse ends polling. */
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INT_SEEN),
	    GT911_ACT_LOG | GT911_ACT_POLL_OFF);
	T_EQ_U32(sm.state, GT911_ST_RUN);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INT_SEEN), 0);

	/* An INT pulse between missed reports starts the count again. */
	sm_run();
	for (i = 1; i < GT911_SM_MISSED; i++)
		(void)gt911_sm_event(&sm, GT911_EV_INT_MISSED);
	(void)gt911_sm_event(&sm, GT911_EV_INT_SEEN);
	for (i = 1; i < GT911_SM_MISSED; i++)
		(void)gt911_sm_event(&sm, GT911_EV_INT_MISSED);
	T_EQ_U32(sm.state, GT911_ST_RUN);
}

static void
test_sm_stop(void)
{
	sm_run();
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_STOP), GT911_ACT_RELEASE_ALL);
	T_EQ_U32(sm.state, GT911_ST_INIT);

	sm_poll();
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_STOP),
	    GT911_ACT_RELEASE_ALL | GT911_ACT_POLL_OFF);
	T_EQ_U32(sm.state, GT911_ST_INIT);

	sm_run();
	(void)gt911_sm_event(&sm, GT911_EV_ESD_RESET);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_STOP), GT911_ACT_RELEASE_ALL);
	T_EQ_U32(sm.state, GT911_ST_INIT);
}

/* Events a state does not expect change nothing. */
static void
test_sm_ignored(void)
{
	sm_run();
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INIT_OK), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INIT_FAIL), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_PROBE_OK), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_PROBE_FAIL), 0);
	T_EQ_U32(sm.state, GT911_ST_RUN);

	sm_run();
	(void)gt911_sm_event(&sm, GT911_EV_ESD_RESET);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_TICK), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INT_SEEN), 0);
	T_EQ_U32(gt911_sm_event(&sm, GT911_EV_INT_MISSED), 0);
	T_EQ_U32(sm.state, GT911_ST_REINIT);
}

static void
test_sm_names(void)
{
	enum gt911_state st;
	enum gt911_event ev;

	for (st = GT911_ST_INIT; st <= GT911_ST_RECOVERY; st++)
		T_ASSERT(strcmp(gt911_state_name(st), "?") != 0);
	for (ev = GT911_EV_INIT_OK; ev <= GT911_EV_STOP; ev++)
		T_ASSERT(strcmp(gt911_event_text(ev), "?") != 0);
	T_ASSERT(strcmp(gt911_state_name(GT911_ST_RECOVERY), "RECOVERY") == 0);
}

/* Part 2: the driver core against the simulated GT911. */

static struct gt911_simdev sd;
static struct gt911_core core;

static uint64_t host_us; /* the fake host clock */
static uint64_t next_tick_us;
static uint64_t next_poll_us;
static uint32_t int_events; /* INT events not handled yet */

/* What the core did through its hooks. */
static struct {
	bool armed;
	enum gt911_edge edge;
	bool polling;
	uint32_t packets;
	uint8_t down;	   /* fingers down in the last packet */
	uint32_t releases; /* packets that lifted the last finger */
	uint32_t geometry;
	uint32_t stuck; /* checks that found a finger down, not reading */
	size_t nlog;
	char log[LOG_LINES][GT911_LOG_LINE];
} env;

static uint64_t
s_now_us(void *arg)
{
	(void)arg;
	return (host_us);
}

static void
s_sleep_us(void *arg, uint32_t us)
{
	(void)arg;
	host_us += us;
}

static void
s_int_event(void *arg)
{
	(void)arg;
	int_events++;
}

static const struct gt911_simdev_hooks sim_hooks = {
	.now_us = s_now_us,
	.sleep_us = s_sleep_us,
	.int_event = s_int_event,
	.arg = NULL,
};

/*
 * The simulator's bus operations, with one fault the simulator cannot
 * make: a refused status clear right after a good report read.
 */
static uint32_t fail_clears; /* status clears still to refuse */

static int
b_xfer(void *arg, uint8_t addr, const uint8_t *w, size_t wlen, uint8_t *r,
    size_t rlen)
{
	if (fail_clears > 0 && wlen == 3 && rlen == 0 &&
	    w[0] == (GT911_REG_STATUS >> 8) &&
	    w[1] == (GT911_REG_STATUS & 0xff)) {
		fail_clears--;
		return (EIO);
	}
	return (gt911_simdev_bus_ops.xfer(arg, addr, w, wlen, r, rlen));
}

static int
b_int_pin(void *arg, enum gt911_pin state)
{
	return (gt911_simdev_bus_ops.int_pin(arg, state));
}

static int
b_rst_pin(void *arg, bool assert)
{
	return (gt911_simdev_bus_ops.rst_pin(arg, assert));
}

static void
b_delay_us(void *arg, uint32_t us)
{
	gt911_simdev_bus_ops.delay_us(arg, us);
}

static const struct gt911_bus_ops bus_ops = {
	.xfer = b_xfer,
	.int_pin = b_int_pin,
	.rst_pin = b_rst_pin,
	.delay_us = b_delay_us,
};

static void
h_packet(void *arg, const struct gt911_contacts *c)
{
	uint8_t down, i;

	(void)arg;
	down = 0;
	for (i = 0; i < c->nslots; i++)
		if (c->slot[i].used && c->slot[i].down)
			down++;
	if (env.down > 0 && down == 0)
		env.releases++;
	env.down = down;
	env.packets++;
}

static void
h_geometry(void *arg)
{
	(void)arg;
	env.geometry++;
}

static int
h_int_arm(void *arg, enum gt911_edge edge)
{
	(void)arg;
	env.armed = edge != GT911_EDGE_NONE;
	env.edge = edge;
	gt911_simdev_arm(&sd, env.armed);
	return (0);
}

static int
h_poll(void *arg, bool on)
{
	(void)arg;
	if (on && !env.polling)
		next_poll_us = host_us + POLL_US;
	env.polling = on;
	return (0);
}

static void
h_log(void *arg, enum gt911_log_level level, const char *line)
{
	(void)arg;
	(void)level;
	if (env.nlog < LOG_LINES)
		snprintf(env.log[env.nlog], sizeof(env.log[0]), "%s", line);
	env.nlog++;
}

static uint64_t
h_now_ms(void *arg)
{
	(void)arg;
	return (host_us / 1000);
}

static const struct gt911_core_hooks core_hooks = {
	.packet = h_packet,
	.geometry = h_geometry,
	.int_arm = h_int_arm,
	.poll = h_poll,
	.bus_reset = NULL,
	.xfer_detail = NULL,
	.log = h_log,
	.now_ms = h_now_ms,
	.arg = NULL,
};

/* Log lines that contain s. */
static unsigned int
logged(const char *s)
{
	unsigned int n;
	size_t i;

	n = 0;
	for (i = 0; i < env.nlog && i < LOG_LINES; i++)
		if (strstr(env.log[i], s) != NULL)
			n++;
	return (n);
}

static void
dump_log(void)
{
	size_t i;

	for (i = 0; i < env.nlog && i < LOG_LINES; i++)
		t_diag("log: %s", env.log[i]);
}

/* A finger down while no reports are read would stay down in Screen. */
static void
check(void)
{
	if (!gt911_sm_reading(&core.sm) && env.down > 0)
		env.stuck++;
}

static const struct gt911_core_cfg default_cfg = {
	.chip = {
		.addr = GT911_ADDR_LOW,
		.int_mode = GT911_INT_MODE_KEEP,
	},
};

/* A fresh simulated chip, held in reset, and a core for it. */
static bool
setup_cfg(const struct gt911_core_cfg *cfg)
{
	memset(&env, 0, sizeof(env));
	host_us = 5000000;
	int_events = 0;
	fail_clears = 0;
	gt911_simdev_init(&sd, &sim_hooks);
	return (T_ASSERT(
	    gt911_core_init(&core, cfg, &bus_ops, &sd, &core_hooks) == 0));
}

static bool
setup(void)
{
	return (setup_cfg(&default_cfg));
}

/* Starts the chip; the tick timer starts after, as in the plug-in. */
static int
start(void)
{
	int error;

	error = gt911_core_start(&core);
	next_tick_us = host_us + TICK_US;
	check();
	return (error);
}

/*
 * Runs the event loop for ms milliseconds: a scan every SCAN_US with an
 * INT event per pulse, the tick and, while it runs, the poll timer.
 */
static void
run_ms(uint32_t ms)
{
	uint64_t end;

	end = host_us + (uint64_t)ms * 1000;
	while (host_us < end) {
		host_us += SCAN_US;
		gt911_simdev_scan(&sd);
		while (int_events > 0) {
			int_events--;
			gt911_core_int(&core);
			check();
		}
		while (env.polling && host_us >= next_poll_us) {
			next_poll_us += POLL_US;
			gt911_core_poll(&core);
			check();
		}
		if (host_us >= next_tick_us) {
			next_tick_us += TICK_US;
			gt911_core_tick(&core);
			check();
		}
	}
}

static bool
script(const char *text)
{
	size_t bad;

	return (
	    T_ASSERT(gt911_simdev_script(&sd, text, strlen(text), &bad) == 0));
}

static bool
ctl(const char *text)
{
	size_t bad;

	return (T_ASSERT(gt911_simdev_ctl(&sd, text, strlen(text), &bad) == 0));
}

/* Started with a finger held down, reported. */
static bool
setup_hold(void)
{
	if (!setup() || !script(HOLD) || !T_ASSERT(start() == 0))
		return (false);
	run_ms(500);
	return (T_EQ_U32(core.sm.state, GT911_ST_RUN) && T_EQ_U32(env.down, 1));
}

/* What every test checks at its end. */
static void
done(void)
{
	if (!T_EQ_U32(env.stuck, 0) |
	    !T_EQ_U32(sd.sim.cnt.timing_violations, 0))
		dump_log();
}

/* A chip with 1024x600 and a rising-edge INT in flash. */
static void
set_1024x600(void)
{
	uint8_t cfg[GT911_CFG_LEN + 1];

	memcpy(cfg, sd.sim.flash, sizeof(cfg));
	cfg[GT911_REG_X_MAX - GT911_CFG_FIRST] = 0x00;
	cfg[GT911_REG_X_MAX - GT911_CFG_FIRST + 1] = 0x04;
	cfg[GT911_REG_Y_MAX - GT911_CFG_FIRST] = 0x58;
	cfg[GT911_REG_Y_MAX - GT911_CFG_FIRST + 1] = 0x02;
	cfg[GT911_REG_SW1 - GT911_CFG_FIRST] = GT911_SW1_INT_RISING;
	cfg[GT911_CFG_LEN] = gt911_cfg_checksum(cfg);
	sim_set_config(&sd.sim, cfg);
}

static void
test_core_start(void)
{
	if (!setup() || !T_ASSERT(start() == 0))
		return;
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_ASSERT(!core.provisional);
	T_EQ_U32(core.width, 800);
	T_EQ_U32(core.height, 480);
	T_EQ_U32(core.contacts.nslots, 5);
	T_ASSERT(env.armed);
	T_EQ_U32(env.edge, GT911_EDGE_FALLING);
	T_EQ_U32(env.geometry, 0);
	T_EQ_U32(env.nlog, 0);

	/* Idle: the tick reads the ESD check and looks for a report. */
	run_ms(3000);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(env.packets, 0);
	T_EQ_U32(core.chip.cnt.xfer_errors, 0);

	if (!script(HOLD))
		return;
	run_ms(100);
	T_EQ_U32(env.down, 1);
	T_ASSERT(env.packets > 1);
	done();
}

/*
 * The chip re-initialises itself: the finger is lifted, the chip set up
 * again without a reset, and the finger, still on the panel, comes back.
 */
static void
test_core_esd(void)
{
	uint32_t resets;

	if (!setup_hold())
		return;
	resets = sd.sim.cnt.resets;
	if (!ctl("0 esd\n"))
		return;
	run_ms(1500);
	T_EQ_U32(logged("RUN -> REINIT: the chip re-initialised itself"), 1);
	T_EQ_U32(logged("REINIT -> RUN: chip set up again"), 1);
	T_EQ_U32(env.releases, 1);
	T_EQ_U32(env.down, 1);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(core.sm.cnt.reinits, 1);
	T_EQ_U32(core.chip.cnt.esd_resets, 1);
	T_EQ_U32(sd.sim.cnt.resets, resets);
	T_ASSERT(env.armed);
	/* Armed again: a second ESD event is seen too. */
	if (!ctl("0 esd\n"))
		return;
	run_ms(1500);
	T_EQ_U32(core.sm.cnt.reinits, 2);
	done();
}

/*
 * The panel is unplugged with a finger down: RECOVERY within a tick,
 * the finger lifted at once, retries every tick, one line saying why,
 * and touches again once it is back.
 */
static void
test_core_mute(void)
{
	uint32_t resets;

	if (!setup_hold())
		return;
	resets = sd.sim.cnt.resets;
	if (!ctl("0 mute 5000\n"))
		return;
	run_ms(1100);
	T_EQ_U32(core.sm.state, GT911_ST_RECOVERY);
	T_EQ_U32(logged("RUN -> RECOVERY: I2C transfers failed"), 1);
	T_EQ_U32(env.releases, 1);
	T_EQ_U32(env.down, 0);
	T_ASSERT(!env.armed);

	run_ms(3500);
	T_EQ_U32(core.sm.state, GT911_ST_RECOVERY);
	T_ASSERT(sd.sim.cnt.resets >= resets + 3);
	T_EQ_U32(logged("no answer at 0x5d or 0x14"), 1);

	run_ms(2000);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(logged("RECOVERY -> RUN: chip set up again"), 1);
	T_EQ_U32(env.down, 1);
	T_ASSERT(env.armed);
	T_EQ_U32(core.sm.cnt.recoveries, 1);
	T_EQ_U32(env.geometry, 0);
	/* The counters are logged at each change of state. */
	T_EQ_U32(logged("recoveries 1,"), 2);
	done();
}

/* With no finger down, the tick alone finds an unplugged panel. */
static void
test_core_mute_idle(void)
{
	if (!setup() || !T_ASSERT(start() == 0) || !ctl("0 mute 2000\n"))
		return;
	run_ms(1100);
	T_EQ_U32(core.sm.state, GT911_ST_RECOVERY);
	T_EQ_U32(logged("RUN -> RECOVERY: I2C transfers failed (ESD check)"),
	    1);
	T_EQ_U32(env.releases, 0);
	run_ms(3000);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	done();
}

/* Lost transfers below the limit change nothing. */
static void
test_core_nack_few(void)
{
	if (!setup_hold() || !ctl("0 nack 2\n"))
		return;
	run_ms(2000);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(core.sm.cnt.recoveries, 0);
	T_EQ_U32(core.chip.cnt.xfer_errors, 2);
	T_EQ_U32(env.releases, 0);
	T_EQ_U32(env.down, 1);
	T_EQ_U32(logged("report read failed"), 2);
	done();
}

/* The same on the tick's ESD check, with no finger down. */
static void
test_core_nack_esd(void)
{
	if (!setup() || !T_ASSERT(start() == 0))
		return;
	run_ms(1500);
	if (!ctl("0 nack 2\n"))
		return;
	run_ms(1000);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(core.chip.cnt.xfer_errors, 2);
	T_EQ_U32(logged("ESD check failed"), 2);

	if (!ctl("0 nack 3\n"))
		return;
	run_ms(1000);
	T_EQ_U32(core.sm.cnt.recoveries, 1);
	done();
}

static void
test_core_nack_many(void)
{
	if (!setup_hold() || !ctl("0 nack 5\n"))
		return;
	run_ms(100);
	T_EQ_U32(core.sm.state, GT911_ST_RECOVERY);
	T_EQ_U32(env.down, 0);
	run_ms(4000);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(core.sm.cnt.recoveries, 1);
	T_EQ_U32(env.down, 1);
	done();
}

/* SDA held low: only the chip's reset frees it. */
static void
test_core_sda(void)
{
	uint32_t resets;

	if (!setup_hold())
		return;
	resets = sd.sim.cnt.resets;
	if (!ctl("0 sda\n"))
		return;
	run_ms(100);
	T_EQ_U32(core.sm.state, GT911_ST_RECOVERY);
	T_EQ_U32(env.down, 0);
	run_ms(1500);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(sd.sim.cnt.resets, resets + 1);
	T_EQ_U32(env.down, 1);
	done();
}

static void
test_core_storm(void)
{
	if (!setup() || !T_ASSERT(start() == 0) || !ctl("0 storm 100\n"))
		return;
	run_ms(100);
	T_EQ_U32(core.sm.state, GT911_ST_RECOVERY);
	T_EQ_U32(core.sm.cnt.storms, 1);
	T_EQ_U32(logged("RUN -> RECOVERY: INT pulses with no report"), 1);
	run_ms(1500);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	done();
}

/* Up to the limit in a tick is not a storm, even in every tick. */
static void
test_core_storm_below(void)
{
	char text[32];

	snprintf(text, sizeof(text), "0 storm %u\n", GT911_SM_STORM);
	if (!setup() || !T_ASSERT(start() == 0) || !ctl(text))
		return;
	run_ms(1000);
	if (!ctl(text))
		return;
	run_ms(1000);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(core.sm.cnt.int_empty, 2 * GT911_SM_STORM);
	T_EQ_U32(core.sm.cnt.storms, 0);
	done();
}

/*
 * INT stops moving with a finger down: the tick finds the waiting
 * reports, polling takes over, and the first INT pulse ends it.
 */
static void
test_core_stuck(void)
{
	uint32_t packets;

	if (!setup_hold() || !ctl("0 stuck 8000\n"))
		return;
	run_ms(1500);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_ASSERT(core.sm.cnt.int_missed > 0);
	run_ms(4000);
	T_EQ_U32(core.sm.state, GT911_ST_POLL);
	T_EQ_U32(logged("RUN -> POLL: reports waiting with no INT pulse"), 1);
	T_ASSERT(env.polling);
	T_EQ_U32(env.releases, 0);
	T_EQ_U32(env.down, 1);

	/* Reports keep coming while polling. */
	packets = env.packets;
	run_ms(500);
	T_ASSERT(env.packets >= packets + 40);

	run_ms(3000);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(logged("POLL -> RUN: INT pulses again"), 1);
	T_ASSERT(!env.polling);
	T_EQ_U32(core.sm.cnt.polls, 1);
	T_EQ_U32(env.down, 1);
	done();
}

/* Unplugged while polling: the poll timer stops too. */
static void
test_core_stuck_then_mute(void)
{
	if (!setup_hold() || !ctl("0 stuck 20000\n"))
		return;
	run_ms(5500);
	if (!T_EQ_U32(core.sm.state, GT911_ST_POLL))
		return;
	sim_fault_mute(&sd.sim, true);
	run_ms(200);
	T_EQ_U32(core.sm.state, GT911_ST_RECOVERY);
	T_ASSERT(!env.polling);
	T_EQ_U32(env.down, 0);
	sim_fault_mute(&sd.sim, false);
	done();
}

static void
test_core_bad_frame(void)
{
	if (!setup_hold() || !ctl("0 bad\n"))
		return;
	run_ms(500);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(core.chip.cnt.bad_frames, 1);
	T_EQ_U32(env.releases, 0);
	T_EQ_U32(logged("dropped a report"), 1);
	done();
}

/*
 * No chip at init: the driver starts anyway, with the provisional size,
 * and takes the chip's once it answers.
 */
static void
test_core_absent_at_init(void)
{
	if (!setup())
		return;
	set_1024x600();
	if (!script("0 mute 2500\n" HOLD) || !T_ASSERT(start() == 0))
		return;
	T_EQ_U32(core.sm.state, GT911_ST_RECOVERY);
	T_ASSERT(core.provisional);
	T_EQ_U32(core.width, GT911_PROVISIONAL_W);
	T_EQ_U32(core.height, GT911_PROVISIONAL_H);
	T_EQ_U32(core.contacts.nslots, GT911_MAX_POINTS);
	T_EQ_U32(logged("no answer at 0x5d or 0x14"), 1);
	T_EQ_U32(logged("INIT -> RECOVERY: the chip did not start"), 1);
	T_ASSERT(!env.armed);

	run_ms(1500);
	T_EQ_U32(core.sm.state, GT911_ST_RECOVERY);
	T_EQ_U32(logged("no answer at 0x5d or 0x14"), 1);
	run_ms(2500);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_ASSERT(!core.provisional);
	T_EQ_U32(env.geometry, 1);
	T_EQ_U32(core.width, 1024);
	T_EQ_U32(core.height, 600);
	T_EQ_U32(env.edge, GT911_EDGE_RISING);
	T_EQ_U32(logged("touch area now 1024x600, 5 points"), 1);
	T_EQ_U32(env.down, 1);
	done();
}

/* A panel that comes back with another size: mtouch is told. */
static void
test_core_other_panel(void)
{
	if (!setup_hold() || !ctl("0 mute 1500\n"))
		return;
	run_ms(1100);
	set_1024x600();
	run_ms(2000);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(env.geometry, 1);
	T_EQ_U32(core.width, 1024);
	done();
}

static void
test_core_not_gt911(void)
{
	if (!setup())
		return;
	sim_set_product(&sd.sim, "9110");
	T_EQ_U32(start(), ENODEV);
	T_EQ_U32(logged("not a GT911: product ID 39 31 31 30"), 1);
}

/* With no size from the chip or the options, the driver cannot start. */
static void
test_core_no_size(void)
{
	struct gt911_core_cfg cfg = default_cfg;
	uint8_t blk[GT911_CFG_LEN + 1];

	if (!setup())
		return;
	memcpy(blk, sd.sim.flash, sizeof(blk));
	memset(blk + (GT911_REG_X_MAX - GT911_CFG_FIRST), 0, 4);
	blk[GT911_CFG_LEN] = gt911_cfg_checksum(blk);
	sim_set_config(&sd.sim, blk);
	T_EQ_U32(start(), ERANGE);

	cfg.width = 640;
	cfg.height = 400;
	if (!setup_cfg(&cfg))
		return;
	sim_set_config(&sd.sim, blk);
	T_EQ_U32(start(), 0);
	T_EQ_U32(core.width, 640);
}

/*
 * cfg_write: the block is written once. An ESD re-init and a recovery
 * find the flash holding it already and write nothing.
 */
static void
test_core_cfg_once(void)
{
	struct gt911_core_cfg cfg = default_cfg;

	cfg.chip.cfg_write = true;
	cfg.chip.x_max = 1024;
	cfg.chip.y_max = 600;
	if (!setup_cfg(&cfg) || !script(HOLD) || !T_ASSERT(start() == 0))
		return;
	T_EQ_U32(sd.sim.cnt.cfg_writes, 1);
	T_EQ_U32(core.width, 1024);
	T_EQ_U32(logged("configuration written"), 1);
	if (!ctl("0 esd\n"))
		return;
	run_ms(1500);
	T_EQ_U32(core.sm.cnt.reinits, 1);
	if (!ctl("0 mute 1500\n"))
		return;
	run_ms(3000);
	T_EQ_U32(core.sm.cnt.recoveries, 1);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(sd.sim.cnt.cfg_writes, 1);
	T_EQ_U32(core.chip.cnt.cfg_writes, 1);
	done();
}

/*
 * cfg_write over a block that is not valid: nothing is written, the
 * driver runs on the chip's own configuration and does not try again.
 */
static void
test_core_cfg_refused(void)
{
	struct gt911_core_cfg cfg = default_cfg;
	uint8_t blk[GT911_CFG_LEN + 1];

	cfg.chip.cfg_write = true;
	cfg.chip.x_max = 1024;
	if (!setup_cfg(&cfg))
		return;
	memcpy(blk, sd.sim.flash, sizeof(blk));
	blk[GT911_CFG_LEN] ^= 0xff;
	sim_set_config(&sd.sim, blk);
	if (!script(HOLD) || !T_ASSERT(start() == 0))
		return;
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_ASSERT(core.cfg_refused);
	T_EQ_U32(logged("cfg_write is off"), 1);
	T_EQ_U32(core.width, 800);
	if (!ctl("0 esd\n"))
		return;
	run_ms(1500);
	T_EQ_U32(core.sm.cnt.reinits, 1);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(logged("cfg_write is off"), 1);
	T_EQ_U32(sd.sim.cnt.cfg_writes, 0);
	T_EQ_U32(env.down, 1);
	done();
}

static void
test_core_stop(void)
{
	if (!setup_hold())
		return;
	gt911_core_stop(&core);
	T_EQ_U32(core.sm.state, GT911_ST_INIT);
	T_EQ_U32(env.down, 0);
	T_EQ_U32(env.releases, 1);
	done();

	if (!setup_hold() || !ctl("0 stuck 20000\n"))
		return;
	run_ms(5500);
	if (!T_EQ_U32(core.sm.state, GT911_ST_POLL))
		return;
	gt911_core_stop(&core);
	T_ASSERT(!env.polling);
	T_EQ_U32(env.down, 0);
}

/*
 * A failed status clear counts as a failed transfer, though the report
 * read before it was passed on: the chip announces it again (PG 5).
 */
static void
test_core_clear_fail(void)
{
	uint32_t packets;

	if (!setup_hold())
		return;
	packets = env.packets;
	fail_clears = GT911_SM_FAILS - 1;
	run_ms(100);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(fail_clears, 0);
	T_EQ_U32(logged("clearing the report status failed"),
	    GT911_SM_FAILS - 1);
	T_ASSERT(env.packets >= packets + GT911_SM_FAILS);
	T_EQ_U32(env.down, 1);

	fail_clears = GT911_SM_FAILS;
	run_ms(100);
	T_EQ_U32(core.sm.state, GT911_ST_RECOVERY);
	T_EQ_U32(env.down, 0);
	run_ms(1500);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	T_EQ_U32(env.down, 1);
	done();
}

/* The rate limit: a fault on every report gives a few lines a second. */
static void
test_core_log_limit(void)
{
	uint32_t i;

	if (!setup_hold())
		return;
	for (i = 0; i < 100; i++) {
		sim_fault_bad_count(&sd.sim);
		run_ms(10);
	}
	T_EQ_U32(core.chip.cnt.bad_frames, 100);
	T_ASSERT(logged("dropped a report") <= 2 * GT911_LOG_BURST);
	/* The next line, a second later, says how many were left out. */
	run_ms(1000);
	sim_fault_bad_count(&sd.sim);
	run_ms(10);
	T_EQ_U32(logged("more 'bad report' lines not logged"), 1);
	done();
}

/*
 * verbose=1 logs the counters on a tick when a fault counter changed,
 * but not for packets, nor for the quiet retries of RECOVERY.
 */
static void
test_core_counters_on_change(void)
{
	unsigned int n;
	uint32_t i;

	if (!setup_hold())
		return;
	/* Packets alone are not a change. */
	gt911_core_log_counters_on_change(&core);
	run_ms(200);
	gt911_core_log_counters_on_change(&core);
	T_EQ_U32(logged("packets "), 0);

	if (!ctl("0 mute 4000\n"))
		return;
	run_ms(1100);
	T_EQ_U32(core.sm.state, GT911_ST_RECOVERY);
	n = logged("packets ");
	for (i = 0; i < 3; i++) {
		run_ms(1000);
		gt911_core_log_counters_on_change(&core);
	}
	T_EQ_U32(core.sm.state, GT911_ST_RECOVERY);
	T_EQ_U32(logged("packets "), n);

	run_ms(1500);
	T_EQ_U32(core.sm.state, GT911_ST_RUN);
	n = logged("packets ");
	if (!ctl("0 nack 1\n"))
		return;
	run_ms(100);
	gt911_core_log_counters_on_change(&core);
	T_EQ_U32(logged("packets "), n + 1);
	done();
}

int
main(void)
{
	static const struct t_case cases[] = {
		T_CASE(test_sm_init),
		T_CASE(test_sm_init_fail),
		T_CASE(test_sm_fails),
		T_CASE(test_sm_fails_cleared),
		T_CASE(test_sm_fails_in_poll),
		T_CASE(test_sm_esd_fail),
		T_CASE(test_sm_esd_reset),
		T_CASE(test_sm_recovery),
		T_CASE(test_sm_storm),
		T_CASE(test_sm_watch),
		T_CASE(test_sm_missed),
		T_CASE(test_sm_stop),
		T_CASE(test_sm_ignored),
		T_CASE(test_sm_names),
		T_CASE(test_core_start),
		T_CASE(test_core_esd),
		T_CASE(test_core_mute),
		T_CASE(test_core_mute_idle),
		T_CASE(test_core_nack_few),
		T_CASE(test_core_nack_esd),
		T_CASE(test_core_nack_many),
		T_CASE(test_core_sda),
		T_CASE(test_core_storm),
		T_CASE(test_core_storm_below),
		T_CASE(test_core_stuck),
		T_CASE(test_core_stuck_then_mute),
		T_CASE(test_core_bad_frame),
		T_CASE(test_core_clear_fail),
		T_CASE(test_core_absent_at_init),
		T_CASE(test_core_other_panel),
		T_CASE(test_core_not_gt911),
		T_CASE(test_core_no_size),
		T_CASE(test_core_cfg_once),
		T_CASE(test_core_cfg_refused),
		T_CASE(test_core_stop),
		T_CASE(test_core_log_limit),
		T_CASE(test_core_counters_on_change),
	};

	return (t_main(cases, T_NCASES(cases)));
}
