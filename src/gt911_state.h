/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The driver's state machine, as plain decisions: given the state and an
 * event, the next state and the actions the caller carries out. The
 * driver core (gt911_core.c) owns the chip, the contacts and the timers;
 * this file owns only the choice, so that the host tests can check every
 * transition.
 *
 *   INIT      not running: before the first start, and after a stop
 *   RUN       reports are read on INT pulses
 *   POLL      INT pulses are being missed: reports are read on a timer
 *   REINIT    the chip re-initialised itself: set it up again
 *   RECOVERY  the chip does not answer or misbehaves: reset it on every
 *             tick until it is back
 *
 * Every way out of RUN or POLL into another state lifts the fingers that
 * are down first, so none stays down while no reports are read.
 *
 * Plain C99 with no OS headers, so the host tests can build it. Not
 * thread-safe: one thread calls it.
 */

#ifndef GT911_STATE_H
#define GT911_STATE_H

#include <stdbool.h>
#include <stdint.h>

enum gt911_state {
	GT911_ST_INIT,
	GT911_ST_RUN,
	GT911_ST_POLL,
	GT911_ST_REINIT,
	GT911_ST_RECOVERY,
};

enum gt911_event {
	GT911_EV_INIT_OK,    /* the chip started at init */
	GT911_EV_INIT_FAIL,  /* it did not answer at init */
	GT911_EV_XFER_OK,    /* a transfer was answered */
	GT911_EV_XFER_FAIL,  /* a transfer failed */
	GT911_EV_ESD_OK,     /* the ESD check is still armed */
	GT911_EV_ESD_RESET,  /* the ESD check reads 0 (PG 3.1) */
	GT911_EV_ESD_FAIL,   /* the ESD check's read failed */
	GT911_EV_INT_SEEN,   /* an INT pulse arrived */
	GT911_EV_INT_EMPTY,  /* the read for an INT pulse found no report */
	GT911_EV_INT_MISSED, /* a report was waiting with no INT pulse */
	GT911_EV_TICK,	     /* the periodic tick */
	GT911_EV_PROBE_OK,   /* the chip is set up again */
	GT911_EV_PROBE_FAIL, /* setting it up failed */
	GT911_EV_STOP,	     /* the driver stops */
};

/* Failed transfers in a row after which the chip counts as gone. */
#define GT911_SM_FAILS 3
/*
 * INT pulses with no report behind them, in one tick, above which INT
 * counts as storming.
 */
#define GT911_SM_STORM 50
/*
 * Ticks that found a report waiting, with no INT pulse at all between
 * them, after which reports are polled.
 */
#define GT911_SM_MISSED 3

/*
 * Actions, carried out in this order. ESD_CHECK, WATCH, REINIT and
 * RESET_PROBE end in an event of their own: ESD_CHECK in ESD_OK,
 * ESD_RESET or ESD_FAIL; WATCH in INT_MISSED, XFER_OK or XFER_FAIL;
 * REINIT and RESET_PROBE in PROBE_OK or PROBE_FAIL.
 */
#define GT911_ACT_LOG	      0x001 /* one line naming the change */
#define GT911_ACT_RELEASE_ALL 0x002 /* lift every finger that is down */
#define GT911_ACT_POLL_OFF    0x004 /* stop the poll timer */
#define GT911_ACT_INT_OFF     0x008 /* disarm the INT event */
#define GT911_ACT_POLL_ON     0x010 /* start the poll timer */
#define GT911_ACT_ESD_CHECK   0x020 /* read ESD_Check */
#define GT911_ACT_WATCH	      0x040 /* read a report INT may not have shown */
#define GT911_ACT_REINIT      0x080 /* probe, configure, arm ESD and INT */
#define GT911_ACT_RESET_PROBE 0x100 /* the same after a hardware reset */

struct gt911_sm_counters {
	uint32_t recoveries; /* RECOVERY entered */
	uint32_t reinits;    /* REINIT entered */
	uint32_t polls;	     /* POLL entered */
	uint32_t storms;     /* INT storms seen */
	uint32_t int_empty;  /* INT pulses with no report */
	uint32_t int_missed; /* reports found with no INT pulse */
};

struct gt911_sm {
	enum gt911_state state;
	bool quiet;	      /* RECOVERY: failed retries are not logged */
	bool int_seen;	      /* an INT pulse since the last tick */
	bool watch;	      /* this tick looks for a missed report */
	unsigned int fails;   /* failed transfers in a row */
	unsigned int empties; /* INT_EMPTY since the last tick */
	unsigned int missed;  /* INT_MISSED with no INT pulse between */
	struct gt911_sm_counters cnt;
};

/* Starts in INIT. */
void gt911_sm_init(struct gt911_sm *sm);

/*
 * Moves sm on by one event and returns the actions (GT911_ACT_*) the
 * caller must carry out. An event a state does not expect changes
 * nothing and returns 0.
 */
unsigned int gt911_sm_event(struct gt911_sm *sm, enum gt911_event ev);

/* Whether reports are read: RUN or POLL. */
bool gt911_sm_reading(const struct gt911_sm *sm);

/* Names for log lines: "RECOVERY", and "I2C transfers failed". */
const char *gt911_state_name(enum gt911_state st);
const char *gt911_event_text(enum gt911_event ev);

#endif /* GT911_STATE_H */
