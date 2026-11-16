/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The driver core; see gt911_core.h. Every function runs on the event
 * thread, except gt911_core_init() and gt911_core_start(), which run on
 * mtouch's thread before the event thread exists.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gt911_core.h"

/* What a report read is for. */
enum read_kind {
	READ_INT,   /* an INT pulse */
	READ_POLL,  /* the poll timer */
	READ_WATCH, /* the tick, after a tick with no INT pulse */
};

static const char *const log_kind_name[GT911_LOG_KINDS] = {
	[GT911_LOG_READ] = "report read",
	[GT911_LOG_BAD_FRAME] = "bad report",
	[GT911_LOG_ESD] = "ESD check",
	[GT911_LOG_SLOT_FULL] = "too many fingers",
	[GT911_LOG_SIM] = "sim_ctl",
};

static void run(struct gt911_core *c, enum gt911_event ev);

/* Formats one log line and hands it to the host. */
void
gt911_core_log(struct gt911_core *c, enum gt911_log_level level,
    const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	(void)vsnprintf(c->line, sizeof(c->line), fmt, ap);
	va_end(ap);
	c->h.log(c->h.arg, level, c->line);
}

/*
 * Returns true if a line of this kind may be logged now: at most
 * GT911_LOG_BURST per second, so a fault that repeats on every report
 * cannot flood the log. The first line of a new second says how many
 * were left out in the one before.
 */
bool
gt911_core_log_ok(struct gt911_core *c, enum gt911_log_kind kind)
{
	struct gt911_ratelimit *rl = &c->rl[kind];
	uint64_t now;

	now = c->h.now_ms(c->h.arg);
	if (now - rl->start_ms >= 1000) {
		if (rl->dropped != 0)
			gt911_core_log(c, GT911_LVL_WARN,
			    "%u more '%s' lines not logged", rl->dropped,
			    log_kind_name[kind]);
		rl->start_ms = now;
		rl->n = 0;
		rl->dropped = 0;
	}
	if (rl->n < GT911_LOG_BURST) {
		rl->n++;
		return (true);
	}
	rl->dropped++;
	return (false);
}

/* Logs every counter, always: at a state change and at fini. */
void
gt911_core_log_counters(struct gt911_core *c)
{
	struct gt911_counters k;
	const struct gt911_sm_counters *s = &c->sm.cnt;

	gt911_get_counters(&c->chip, &k);
	gt911_core_log(c, GT911_LVL_INFO,
	    "packets %u, not ready %u, bad reports %u, I2C errors %u, "
	    "large %u, too many fingers %u, ESD re-inits %u, config writes %u",
	    c->packets, k.not_ready, k.bad_frames, k.xfer_errors, k.large,
	    c->contacts.slot_full, k.esd_resets, k.cfg_writes);
	gt911_core_log(c, GT911_LVL_INFO,
	    "recoveries %u, INT storms %u, polling %u, INT with no report %u, "
	    "reports with no INT %u",
	    s->recoveries, s->storms, s->polls, s->int_empty, s->int_missed);
	c->logged.chip = k;
	c->logged.sm = *s;
	c->logged.slot_full = c->contacts.slot_full;
}

/*
 * Logs the counters if a fault counter changed since they were last
 * logged. Packets and empty reads grow in normal use and do not count.
 * Nor do the failed retries of RECOVERY, which are quiet: the counters
 * are logged when it ends.
 */
void
gt911_core_log_counters_on_change(struct gt911_core *c)
{
	struct gt911_counters k;

	if (!gt911_sm_reading(&c->sm))
		return;
	gt911_get_counters(&c->chip, &k);
	k.not_ready = c->logged.chip.not_ready;
	if (memcmp(&k, &c->logged.chip, sizeof(k)) != 0 ||
	    memcmp(&c->sm.cnt, &c->logged.sm, sizeof(c->sm.cnt)) != 0 ||
	    c->contacts.slot_full != c->logged.slot_full)
		gt911_core_log_counters(c);
}

/* What the bus driver said about the last failed transfer, or "". */
static const char *
xfer_detail(struct gt911_core *c, char *buf, size_t size)
{
	buf[0] = '\0';
	if (c->h.xfer_detail != NULL)
		c->h.xfer_detail(c->h.arg, buf, size);
	return (buf);
}

/*
 * The edge to wait for. A level-triggered INT mode still has an edge
 * when INT becomes active, so low level waits for the falling edge and
 * high level for the rising edge (PG 3.2, Module_Switch1).
 */
static enum gt911_edge
int_edge(uint8_t int_mode)
{
	switch (int_mode) {
	case GT911_SW1_INT_RISING:
	case GT911_SW1_INT_HIGH:
		return (GT911_EDGE_RISING);
	default:
		return (GT911_EDGE_FALLING);
	}
}

static void
send_packet(struct gt911_core *c)
{
	c->h.packet(c->h.arg, &c->contacts);
	c->packets++;
}

/* Lifts every finger that is down, so none stays down in Screen. */
static void
release_all(struct gt911_core *c)
{
	if (gt911_contacts_down(&c->contacts) == 0)
		return;
	gt911_contacts_release_all(&c->contacts);
	send_packet(c);
}

/*
 * The slots and the size mtouch gets before the chip has answered: from
 * the options, or GT911_PROVISIONAL_W x _H and every point the chip can
 * report. No touch arrives until the chip answers and set_geometry()
 * puts in its own values.
 */
static void
set_provisional(struct gt911_core *c)
{
	struct gt911_xform xf;

	memset(&xf, 0, sizeof(xf));
	gt911_contacts_init(&c->contacts,
	    c->cfg.max_touch != 0 ? c->cfg.max_touch : GT911_MAX_POINTS, &xf);
	c->width = c->cfg.width != 0 ? c->cfg.width : GT911_PROVISIONAL_W;
	c->height = c->cfg.height != 0 ? c->cfg.height : GT911_PROVISIONAL_H;
	c->provisional = true;
}

static bool
xform_equal(const struct gt911_xform *a, const struct gt911_xform *b)
{
	return (a->x_max == b->x_max && a->y_max == b->y_max &&
	    a->swap_xy == b->swap_xy && a->invert_x == b->invert_x &&
	    a->invert_y == b->invert_y);
}

/*
 * Sets up the slots and the size reported to mtouch from what the chip
 * reported and the options. After the start, a change (another panel,
 * or the first answer of a chip that was not there at init) is passed to
 * the host through the geometry hook; the slots are empty then, since
 * every path here lifted the fingers first. Returns 0, or ERANGE at init
 * if the size is unknown; later an unknown size keeps the old one.
 */
static int
set_geometry(struct gt911_core *c, bool loud)
{
	struct gt911_xform xf;
	uint16_t h, w;
	uint8_t n;

	memset(&xf, 0, sizeof(xf));
	xf.x_max = c->info.x_max;
	xf.y_max = c->info.y_max;
	xf.swap_xy = c->cfg.swap_xy;
	xf.invert_x = c->cfg.invert_x;
	xf.invert_y = c->cfg.invert_y;
	n = c->info.touch_num;
	if (n == 0 || n > GT911_MAX_POINTS)
		n = GT911_MAX_POINTS;
	if (c->cfg.max_touch != 0 && c->cfg.max_touch < n)
		n = c->cfg.max_touch;
	gt911_xform_size(&xf, &w, &h);
	if (c->cfg.width != 0)
		w = c->cfg.width;
	if (c->cfg.height != 0)
		h = c->cfg.height;

	if (w == 0 || h == 0) {
		if (!c->started) {
			gt911_core_log(c, GT911_LVL_ERROR,
			    "the chip reports no resolution: set width and "
			    "height");
			return (ERANGE);
		}
		if (loud)
			gt911_core_log(c, GT911_LVL_WARN,
			    "the chip reports no resolution: keeping %ux%u",
			    c->width, c->height);
		return (0);
	}
	if (!c->provisional && n == c->contacts.nslots && w == c->width &&
	    h == c->height && xform_equal(&xf, &c->contacts.xf))
		return (0);

	gt911_contacts_init(&c->contacts, n, &xf);
	c->width = w;
	c->height = h;
	c->provisional = false;
	if (c->started) {
		c->geometry_changes++;
		gt911_core_log(c, GT911_LVL_INFO,
		    "touch area now %ux%u, %u points", w, h, n);
		c->h.geometry(c->h.arg);
	}
	return (0);
}

/*
 * Writes the configuration if the options ask for it (gt911_configure()
 * decides whether anything differs). A chip that got the block but does
 * not show it, or a configuration not valid enough to write over, is not
 * written again in this run: every write goes to the chip's flash.
 * Returns 0, or the bus error that kept the block from the chip.
 */
static int
configure(struct gt911_core *c, bool loud)
{
	struct gt911_info *info = &c->info;
	uint32_t writes;
	int error;

	info->cfg_written = false;
	if (c->cfg_refused)
		return (0);
	writes = c->chip.cnt.cfg_writes;
	error = gt911_configure(&c->chip, info);
	if (error == 0) {
		if (info->cfg_written)
			gt911_core_log(c, GT911_LVL_INFO,
			    "configuration written: version %u, %ux%u, %u "
			    "points, INT mode %u",
			    info->cfg_version, info->x_max, info->y_max,
			    info->touch_num, info->int_mode);
		return (0);
	}
	if (error == EBADMSG || c->chip.cnt.cfg_writes != writes) {
		c->cfg_refused = true;
		gt911_core_log(c, GT911_LVL_ERROR,
		    "%s: cfg_write is off until the driver restarts",
		    error == EBADMSG ?
			"the chip's configuration is not valid enough to "
			"change" :
			"the chip did not take the configuration");
		return (0);
	}
	if (loud)
		gt911_core_log(c, GT911_LVL_ERROR,
		    "configuration write failed: %s", strerror(error));
	return (error);
}

/*
 * The start sequence: with reset, the hardware reset that selects the
 * address (PG 4.1, 4.2), else the chip is taken as running; then probe,
 * configuration if allowed, ESD check armed (PG 3.1), slots and size,
 * and the INT event armed for the edge the configuration asks for. INT
 * is disarmed during the reset, whose own edges would look like reports.
 * Logs why it failed if loud. Returns 0 or the error.
 */
static int
restart(struct gt911_core *c, bool reset, bool loud)
{
	struct gt911_info *info = &c->info;
	char st[32];
	int error;

	if (reset) {
		(void)c->h.int_arm(c->h.arg, GT911_EDGE_NONE);
		c->edge = GT911_EDGE_NONE;
		if (c->h.bus_reset != NULL)
			c->h.bus_reset(c->h.arg);
		if ((error = gt911_reset(&c->chip)) != 0) {
			if (loud)
				gt911_core_log(c, GT911_LVL_ERROR,
				    "reset failed: %s", strerror(error));
			return (error);
		}
	}

	error = gt911_probe(&c->chip, info);
	if (error == ENODEV) {
		if (loud)
			gt911_core_log(c, GT911_LVL_ERROR,
			    "not a GT911: product ID %02x %02x %02x %02x",
			    (uint8_t)info->product[0],
			    (uint8_t)info->product[1],
			    (uint8_t)info->product[2],
			    (uint8_t)info->product[3]);
		return (error);
	}
	if (error == EBADMSG) {
		/* The chip still reports; only its configuration is suspect. */
		if (loud)
			gt911_core_log(c, GT911_LVL_WARN,
			    "the chip's configuration is not valid (version "
			    "%u, %ux%u, %u points)",
			    info->cfg_version, info->x_max, info->y_max,
			    info->touch_num);
	} else if (error != 0) {
		if (loud)
			gt911_core_log(c, GT911_LVL_ERROR,
			    "no answer at 0x%02x or 0x%02x: %s%s",
			    GT911_ADDR_LOW, GT911_ADDR_HIGH, strerror(error),
			    xfer_detail(c, st, sizeof(st)));
		return (error);
	}
	if (loud && info->addr != c->cfg.chip.addr)
		gt911_core_log(c, GT911_LVL_WARN,
		    "the chip answered at 0x%02x, not 0x%02x: check the INT "
		    "wire",
		    info->addr, c->cfg.chip.addr);

	if ((error = configure(c, loud)) != 0)
		return (error);
	if ((error = gt911_esd_arm(&c->chip)) != 0) {
		if (loud)
			gt911_core_log(c, GT911_LVL_ERROR,
			    "arming the ESD check failed: %s", strerror(error));
		return (error);
	}
	if ((error = set_geometry(c, loud)) != 0)
		return (error);
	c->edge = int_edge(info->int_mode);
	if ((error = c->h.int_arm(c->h.arg, c->edge)) != 0) {
		if (loud)
			gt911_core_log(c, GT911_LVL_ERROR,
			    "cannot arm the INT event: %s", strerror(error));
		c->edge = GT911_EDGE_NONE;
		return (error);
	}
	return (0);
}

/* Passes a good report to mtouch. */
static void
serve(struct gt911_core *c, const struct gt911_report *rep)
{
	uint32_t slot_full;

	slot_full = c->contacts.slot_full;
	gt911_contacts_update(&c->contacts, rep);
	if (c->contacts.slot_full != slot_full &&
	    gt911_core_log_ok(c, GT911_LOG_SLOT_FULL))
		gt911_core_log(c, GT911_LVL_WARN,
		    "more than %u fingers: the others are not reported",
		    c->contacts.nslots);
	send_packet(c);
}

/*
 * Reads one report and passes it to mtouch. Returns the event for the
 * state machine: XFER_FAIL if a transfer failed (the report may still
 * have been passed on, when only the status clear failed); for a read
 * that found nothing, INT_EMPTY if an INT pulse announced it; for a
 * report found by the tick, INT_MISSED; else XFER_OK.
 */
static enum gt911_event
read_once(struct gt911_core *c, enum read_kind kind)
{
	struct gt911_report rep;
	uint32_t errors;
	char st[32];
	int error;

	errors = c->chip.cnt.xfer_errors;
	error = gt911_read_report(&c->chip, &rep);
	if (error == EBADMSG) {
		/* Corrupt data must not move or lift a finger. */
		if (gt911_core_log_ok(c, GT911_LOG_BAD_FRAME))
			gt911_core_log(c, GT911_LVL_WARN,
			    "dropped a report with more points than the chip "
			    "reports");
		return (c->chip.cnt.xfer_errors != errors ? GT911_EV_XFER_FAIL :
							    GT911_EV_XFER_OK);
	}
	if (error != 0) {
		/*
		 * The status stays set, so the chip signals the same report
		 * again (PG 5).
		 */
		if (gt911_core_log_ok(c, GT911_LOG_READ))
			gt911_core_log(c, GT911_LVL_WARN,
			    "report read failed: %s%s", strerror(error),
			    xfer_detail(c, st, sizeof(st)));
		return (GT911_EV_XFER_FAIL);
	}
	if (rep.ready)
		serve(c, &rep);
	if (c->chip.cnt.xfer_errors != errors) {
		if (gt911_core_log_ok(c, GT911_LOG_READ))
			gt911_core_log(c, GT911_LVL_WARN,
			    "clearing the report status failed%s",
			    xfer_detail(c, st, sizeof(st)));
		return (GT911_EV_XFER_FAIL);
	}
	if (rep.ready)
		return (kind == READ_WATCH ? GT911_EV_INT_MISSED :
					     GT911_EV_XFER_OK);
	return (kind == READ_INT ? GT911_EV_INT_EMPTY : GT911_EV_XFER_OK);
}

/*
 * The ESD check (PG 3.1). The chip clears ESD_Check when it initialises,
 * so 0 there means it has re-initialised itself since the check was
 * armed, from its flash configuration.
 */
static enum gt911_event
esd_check(struct gt911_core *c)
{
	bool reset_seen;
	char st[32];
	int error;

	error = gt911_esd_check(&c->chip, &reset_seen);
	if (error != 0) {
		if (gt911_core_log_ok(c, GT911_LOG_ESD))
			gt911_core_log(c, GT911_LVL_WARN,
			    "ESD check failed: %s%s", strerror(error),
			    xfer_detail(c, st, sizeof(st)));
		return (GT911_EV_ESD_FAIL);
	}
	return (reset_seen ? GT911_EV_ESD_RESET : GT911_EV_ESD_OK);
}

/*
 * Feeds ev to the state machine and carries out its actions, with the
 * events they end in, until none is left.
 */
static void
run(struct gt911_core *c, enum gt911_event ev)
{
	enum gt911_state from;
	unsigned int act;
	int error;

	for (;;) {
		from = c->sm.state;
		act = gt911_sm_event(&c->sm, ev);
		if ((act & GT911_ACT_LOG) != 0) {
			gt911_core_log(c,
			    c->sm.state == GT911_ST_RUN ? GT911_LVL_INFO :
							  GT911_LVL_WARN,
			    "%s -> %s: %s", gt911_state_name(from),
			    gt911_state_name(c->sm.state),
			    gt911_event_text(ev));
			gt911_core_log_counters(c);
		}
		if ((act & GT911_ACT_RELEASE_ALL) != 0)
			release_all(c);
		if ((act & GT911_ACT_POLL_OFF) != 0)
			(void)c->h.poll(c->h.arg, false);
		if ((act & GT911_ACT_INT_OFF) != 0) {
			(void)c->h.int_arm(c->h.arg, GT911_EDGE_NONE);
			c->edge = GT911_EDGE_NONE;
		}
		if ((act & GT911_ACT_POLL_ON) != 0 &&
		    (error = c->h.poll(c->h.arg, true)) != 0)
			gt911_core_log(c, GT911_LVL_ERROR,
			    "cannot start the poll timer: %s; reports are "
			    "read on the tick only",
			    strerror(error));
		if ((act & GT911_ACT_ESD_CHECK) != 0) {
			ev = esd_check(c);
			continue;
		}
		if ((act & GT911_ACT_WATCH) != 0) {
			ev = read_once(c, READ_WATCH);
			continue;
		}
		if ((act & (GT911_ACT_REINIT | GT911_ACT_RESET_PROBE)) != 0) {
			error = restart(c, (act & GT911_ACT_RESET_PROBE) != 0,
			    !c->sm.quiet);
			ev = error == 0 ? GT911_EV_PROBE_OK :
					  GT911_EV_PROBE_FAIL;
			continue;
		}
		return;
	}
}

/*
 * Sets up the core for the chip behind ops, with the settings in cfg and
 * the host's hooks. Does no I/O. Returns 0, or EINVAL for settings the
 * protocol layer refuses.
 */
int
gt911_core_init(struct gt911_core *c, const struct gt911_core_cfg *cfg,
    const struct gt911_bus_ops *ops, void *ops_arg,
    const struct gt911_core_hooks *h)
{
	int error;

	memset(c, 0, sizeof(*c));
	c->cfg = *cfg;
	c->h = *h;
	if ((error = gt911_init(&c->chip, ops, ops_arg, &cfg->chip)) != 0)
		return (error);
	gt911_sm_init(&c->sm);
	c->edge = GT911_EDGE_NONE;
	set_provisional(c);
	return (0);
}

/*
 * Starts the chip, at init. A chip that does not answer, or fails on the
 * way, does not stop the driver: the core then starts in RECOVERY with
 * the provisional size and slots, and the tick retries. Returns 0 (the
 * state says which), ENODEV for a chip that is not a GT911, or ERANGE if
 * neither the chip nor the options give a size.
 */
int
gt911_core_start(struct gt911_core *c)
{
	int error;

	error = restart(c, true, true);
	if (error == ENODEV || error == ERANGE)
		return (error);
	c->started = true;
	run(c, error == 0 ? GT911_EV_INIT_OK : GT911_EV_INIT_FAIL);
	return (0);
}

/* An INT pulse: one report read, if reports are read in this state. */
void
gt911_core_int(struct gt911_core *c)
{
	run(c, GT911_EV_INT_SEEN);
	if (gt911_sm_reading(&c->sm))
		run(c, read_once(c, READ_INT));
}

/* The poll timer: one report read while INT pulses are missed. */
void
gt911_core_poll(struct gt911_core *c)
{
	if (c->sm.state == GT911_ST_POLL)
		run(c, read_once(c, READ_POLL));
}

/* The periodic tick: ESD check and INT watch, or a recovery retry. */
void
gt911_core_tick(struct gt911_core *c)
{
	run(c, GT911_EV_TICK);
}

/* The driver stops: lifts every finger still down. */
void
gt911_core_stop(struct gt911_core *c)
{
	run(c, GT911_EV_STOP);
}
