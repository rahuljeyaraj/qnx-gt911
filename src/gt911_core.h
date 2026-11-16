/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The driver core: starts the chip, reads its reports into the contact
 * slots, runs the ESD check, and carries out what the state machine
 * (gt911_state.c) decides when the chip or its wiring fails. It does no
 * I/O of its own: the chip is reached through struct gt911_bus_ops, and
 * mtouch, the INT event, the poll timer and the log through struct
 * gt911_core_hooks. So the plug-in glue (gt911_mtouch.c) runs it on QNX,
 * and the host tests run it against the simulated GT911.
 *
 * Portable C99. Not thread-safe: the event thread calls it, and mtouch's
 * thread at init before the event thread exists.
 */

#ifndef GT911_CORE_H
#define GT911_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gt911.h"
#include "gt911_contacts.h"
#include "gt911_state.h"

/* Period of the poll timer while INT pulses are missed (PG 5). */
#define GT911_POLL_MS 10

/*
 * The size and slot count mtouch is told while the chip has not
 * answered yet, unless the width, height and max_touch options set them.
 * They change once it answers.
 */
#define GT911_PROVISIONAL_W 800
#define GT911_PROVISIONAL_H 480

/* Lines logged per kind of fault and second; the rest are counted. */
#define GT911_LOG_BURST 5

/* The longest log line, with its NUL. */
#define GT911_LOG_LINE 192

/* Which INT edge raises an INT event. */
enum gt911_edge {
	GT911_EDGE_NONE,
	GT911_EDGE_RISING,
	GT911_EDGE_FALLING,
};

enum gt911_log_level {
	GT911_LVL_INFO,
	GT911_LVL_WARN,
	GT911_LVL_ERROR,
};

/* Kinds of log line that are rate-limited. */
enum gt911_log_kind {
	GT911_LOG_READ,	     /* report read failed */
	GT911_LOG_BAD_FRAME, /* report with a bad point count */
	GT911_LOG_ESD,	     /* ESD check failed */
	GT911_LOG_SLOT_FULL, /* more fingers than slots */
	GT911_LOG_SIM,	     /* sim_ctl problems (the glue's) */
	GT911_LOG_KINDS,
};

/* What the host provides. Each function gets arg. */
struct gt911_core_hooks {
	/* Passes every slot of c to mtouch in one packet. */
	void (*packet)(void *arg, const struct gt911_contacts *c);
	/*
	 * The size or the slot count changed after the start; tell mtouch.
	 * Event thread.
	 */
	void (*geometry)(void *arg);
	/* Arms the INT event for edge, or disarms it. */
	int (*int_arm)(void *arg, enum gt911_edge edge);
	/* Starts (every GT911_POLL_MS) or stops the poll timer. */
	int (*poll)(void *arg, bool on);
	/* Resets the I2C bus controller, if the bus driver can. May be NULL. */
	void (*bus_reset)(void *arg);
	/*
	 * Writes what the bus driver said about the last failed transfer
	 * into buf, as " (I2C status 0x10)". May be NULL.
	 */
	void (*xfer_detail)(void *arg, char *buf, size_t size);
	/* One log line, without a newline. */
	void (*log)(void *arg, enum gt911_log_level level, const char *line);
	/* A monotonic clock in milliseconds, for the rate limits. */
	uint64_t (*now_ms)(void *arg);
	void *arg;
};

/* What the driver is asked to do, from the options. */
struct gt911_core_cfg {
	struct gt911_cfg chip;
	bool swap_xy;
	bool invert_x;
	bool invert_y;
	uint8_t max_touch; /* 0: the chip's */
	uint16_t width;	   /* 0: the chip's */
	uint16_t height;   /* 0: the chip's */
};

struct gt911_ratelimit {
	uint64_t start_ms; /* start of the current second */
	uint32_t n;	   /* lines logged in it */
	uint32_t dropped;  /* lines not logged in it */
};

/* The counters as last logged. */
struct gt911_core_logged {
	struct gt911_counters chip;
	struct gt911_sm_counters sm;
	uint32_t slot_full;
};

struct gt911_core {
	struct gt911_core_cfg cfg;
	struct gt911_core_hooks h;
	struct gt911 chip;
	struct gt911_info info;
	struct gt911_contacts contacts;
	struct gt911_sm sm;
	enum gt911_edge edge; /* the edge INT is armed for */
	uint16_t width;	      /* reported to mtouch */
	uint16_t height;      /* reported to mtouch */
	bool started;	      /* gt911_core_start() has returned */
	bool provisional;     /* the size and slots are not the chip's yet */
	bool cfg_refused;     /* the configuration is not written again */
	uint32_t packets;     /* packets passed to mtouch */
	uint32_t geometry_changes;
	struct gt911_ratelimit rl[GT911_LOG_KINDS];
	struct gt911_core_logged logged;
	char line[GT911_LOG_LINE];
};

int gt911_core_init(struct gt911_core *c, const struct gt911_core_cfg *cfg,
    const struct gt911_bus_ops *ops, void *ops_arg,
    const struct gt911_core_hooks *h);
int gt911_core_start(struct gt911_core *c);
void gt911_core_int(struct gt911_core *c);
void gt911_core_poll(struct gt911_core *c);
void gt911_core_tick(struct gt911_core *c);
void gt911_core_stop(struct gt911_core *c);
bool gt911_core_log_ok(struct gt911_core *c, enum gt911_log_kind kind);
void gt911_core_log(struct gt911_core *c, enum gt911_log_level level,
    const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 3, 4)))
#endif
    ;
void gt911_core_log_counters(struct gt911_core *c);
void gt911_core_log_counters_on_change(struct gt911_core *c);

#endif /* GT911_CORE_H */
