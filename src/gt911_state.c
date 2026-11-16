/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The driver's state machine; see gt911_state.h.
 *
 * The rules behind the table:
 * - A failed transfer leaves the chip's buffer status set, so the chip
 *   announces the same report again (PG 5); only GT911_SM_FAILS in a row
 *   mean the chip is gone. Failed transfers count in every state.
 * - With no finger down the tick's ESD check is the only transfer, so a
 *   failed one is tried again at once: a chip that is gone is found
 *   within one tick, and a single lost transfer still changes nothing.
 * - An ESD re-initialisation keeps the chip running with its flash
 *   configuration (PG 3.1), so REINIT sets it up again without a reset.
 *   If that fails, RECOVERY takes over.
 * - In RECOVERY the chip gets a hardware reset on every tick. The first
 *   failed retry after RUN logs why; the rest are quiet until the chip
 *   is back.
 * - The tick looks for a report that INT did not announce only when no
 *   INT pulse came in the tick before. Polling ends with the first INT
 *   pulse.
 */

#include <stdbool.h>
#include <stdint.h>

#include "gt911_state.h"

void
gt911_sm_init(struct gt911_sm *sm)
{
	sm->state = GT911_ST_INIT;
	sm->quiet = false;
	sm->int_seen = false;
	sm->watch = false;
	sm->fails = 0;
	sm->empties = 0;
	sm->missed = 0;
	sm->cnt = (struct gt911_sm_counters) { 0 };
}

/* Enters RUN with every fault count cleared. */
static void
enter_run(struct gt911_sm *sm)
{
	sm->state = GT911_ST_RUN;
	sm->quiet = false;
	sm->int_seen = false;
	sm->watch = false;
	sm->fails = 0;
	sm->empties = 0;
	sm->missed = 0;
}

/*
 * Leaves RUN or POLL for RECOVERY. Returns the actions: the fingers are
 * lifted and INT is disarmed until a reset has set the chip up again.
 */
static unsigned int
enter_recovery(struct gt911_sm *sm)
{
	unsigned int act;

	act = GT911_ACT_LOG | GT911_ACT_RELEASE_ALL | GT911_ACT_INT_OFF;
	if (sm->state == GT911_ST_POLL)
		act |= GT911_ACT_POLL_OFF;
	sm->state = GT911_ST_RECOVERY;
	sm->quiet = false;
	sm->cnt.recoveries++;
	return (act);
}

/* RUN and POLL: reports are read. */
static unsigned int
reading_event(struct gt911_sm *sm, enum gt911_event ev)
{
	bool poll;

	poll = sm->state == GT911_ST_POLL;
	switch (ev) {
	case GT911_EV_XFER_OK:
		sm->fails = 0;
		return (0);
	case GT911_EV_XFER_FAIL:
		if (++sm->fails < GT911_SM_FAILS)
			return (0);
		return (enter_recovery(sm));
	case GT911_EV_ESD_OK:
		sm->fails = 0;
		return (!poll && sm->watch ? GT911_ACT_WATCH : 0);
	case GT911_EV_ESD_FAIL:
		if (++sm->fails < GT911_SM_FAILS)
			return (GT911_ACT_ESD_CHECK);
		return (enter_recovery(sm));
	case GT911_EV_ESD_RESET:
		sm->state = GT911_ST_REINIT;
		sm->quiet = false;
		sm->cnt.reinits++;
		return (GT911_ACT_LOG | GT911_ACT_RELEASE_ALL |
		    (poll ? GT911_ACT_POLL_OFF : 0) | GT911_ACT_REINIT);
	case GT911_EV_INT_SEEN:
		sm->int_seen = true;
		sm->missed = 0;
		if (!poll)
			return (0);
		sm->state = GT911_ST_RUN;
		return (GT911_ACT_LOG | GT911_ACT_POLL_OFF);
	case GT911_EV_INT_EMPTY:
		sm->fails = 0;
		sm->cnt.int_empty++;
		if (poll || ++sm->empties <= GT911_SM_STORM)
			return (0);
		sm->cnt.storms++;
		return (enter_recovery(sm));
	case GT911_EV_INT_MISSED:
		sm->fails = 0;
		sm->cnt.int_missed++;
		if (poll || ++sm->missed < GT911_SM_MISSED)
			return (0);
		sm->state = GT911_ST_POLL;
		sm->cnt.polls++;
		return (GT911_ACT_LOG | GT911_ACT_POLL_ON);
	case GT911_EV_TICK:
		sm->empties = 0;
		sm->watch = !sm->int_seen;
		sm->int_seen = false;
		return (GT911_ACT_ESD_CHECK);
	default:
		return (0);
	}
}

unsigned int
gt911_sm_event(struct gt911_sm *sm, enum gt911_event ev)
{
	unsigned int act;

	if (ev == GT911_EV_STOP) {
		act = GT911_ACT_RELEASE_ALL;
		if (sm->state == GT911_ST_POLL)
			act |= GT911_ACT_POLL_OFF;
		sm->state = GT911_ST_INIT;
		return (act);
	}

	switch (sm->state) {
	case GT911_ST_INIT:
		if (ev == GT911_EV_INIT_OK) {
			enter_run(sm);
			return (0);
		}
		if (ev == GT911_EV_INIT_FAIL) {
			/* Init has logged why already. */
			sm->state = GT911_ST_RECOVERY;
			sm->quiet = true;
			sm->cnt.recoveries++;
			return (GT911_ACT_LOG | GT911_ACT_INT_OFF);
		}
		return (0);
	case GT911_ST_RUN:
	case GT911_ST_POLL:
		return (reading_event(sm, ev));
	case GT911_ST_REINIT:
	case GT911_ST_RECOVERY:
		break;
	}

	/* REINIT and RECOVERY: no reports are read. */
	switch (ev) {
	case GT911_EV_XFER_OK:
		sm->fails = 0;
		return (0);
	case GT911_EV_XFER_FAIL:
	case GT911_EV_ESD_FAIL:
		sm->fails++;
		return (0);
	case GT911_EV_TICK:
		return (
		    sm->state == GT911_ST_RECOVERY ? GT911_ACT_RESET_PROBE : 0);
	case GT911_EV_PROBE_OK:
		enter_run(sm);
		return (GT911_ACT_LOG);
	case GT911_EV_PROBE_FAIL:
		if (sm->state == GT911_ST_RECOVERY) {
			sm->quiet = true;
			return (0);
		}
		/* REINIT logged why; the fingers were lifted on entry. */
		sm->state = GT911_ST_RECOVERY;
		sm->quiet = true;
		sm->cnt.recoveries++;
		return (GT911_ACT_LOG | GT911_ACT_INT_OFF);
	default:
		return (0);
	}
}

bool
gt911_sm_reading(const struct gt911_sm *sm)
{
	return (sm->state == GT911_ST_RUN || sm->state == GT911_ST_POLL);
}

const char *
gt911_state_name(enum gt911_state st)
{
	switch (st) {
	case GT911_ST_INIT:
		return ("INIT");
	case GT911_ST_RUN:
		return ("RUN");
	case GT911_ST_POLL:
		return ("POLL");
	case GT911_ST_REINIT:
		return ("REINIT");
	case GT911_ST_RECOVERY:
		return ("RECOVERY");
	}
	return ("?");
}

const char *
gt911_event_text(enum gt911_event ev)
{
	switch (ev) {
	case GT911_EV_INIT_OK:
		return ("chip started");
	case GT911_EV_INIT_FAIL:
		return ("the chip did not start");
	case GT911_EV_XFER_OK:
		return ("transfer answered");
	case GT911_EV_XFER_FAIL:
		return ("I2C transfers failed");
	case GT911_EV_ESD_OK:
		return ("ESD check passed");
	case GT911_EV_ESD_RESET:
		return ("the chip re-initialised itself (ESD check)");
	case GT911_EV_ESD_FAIL:
		return ("I2C transfers failed (ESD check)");
	case GT911_EV_INT_SEEN:
		return ("INT pulses again");
	case GT911_EV_INT_EMPTY:
		return ("INT pulses with no report (INT storm)");
	case GT911_EV_INT_MISSED:
		return ("reports waiting with no INT pulse");
	case GT911_EV_TICK:
		return ("tick");
	case GT911_EV_PROBE_OK:
		return ("chip set up again");
	case GT911_EV_PROBE_FAIL:
		return ("setting up the chip failed");
	case GT911_EV_STOP:
		return ("stopped");
	}
	return ("?");
}
