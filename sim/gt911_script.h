/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Scenario player for the simulated GT911: a list of timed touches and
 * faults, parsed from text and played against a struct gt911_sim on its
 * virtual clock. One command per line:
 *
 *	<delay_ms> <command> [arguments]
 *
 * delay_ms is the time since the previous line ran (for the first line,
 * since sim_script_start()). Commands:
 *
 *	down <id> <x> <y>	a finger with track ID id touches at x, y
 *	move <id> <x> <y>	finger id moves to x, y
 *	up <id>			finger id lifts
 *	esd			the chip re-initialises itself
 *	mute <ms>		the panel is unplugged for ms
 *	nack <n>		the next n transfers are not acknowledged
 *	stuck <ms>		INT does not move for ms
 *	storm <n>		n INT pulses with no report
 *	sda			SDA is stuck low until the next reset
 *	bad			the next report has a bad point count
 *	loop			start again from the first line
 *
 * Numbers are decimal. "#" starts a comment; blank lines are ignored.
 */

#ifndef GT911_SCRIPT_H
#define GT911_SCRIPT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gt911_sim.h"

#define SIM_SCRIPT_LINES  64	  /* lines in one script */
#define SIM_SCRIPT_MAX_MS 3600000 /* largest delay or duration */
#define SIM_SCRIPT_MAX_N  1000	  /* largest count */

enum sim_cmd {
	SIM_CMD_DOWN,
	SIM_CMD_MOVE,
	SIM_CMD_UP,
	SIM_CMD_ESD,
	SIM_CMD_MUTE,
	SIM_CMD_NACK,
	SIM_CMD_STUCK,
	SIM_CMD_STORM,
	SIM_CMD_SDA,
	SIM_CMD_BAD,
	SIM_CMD_LOOP,
};

struct sim_line {
	uint32_t delay_ms;
	enum sim_cmd cmd;
	uint32_t arg[3];
};

struct sim_script {
	struct sim_line line[SIM_SCRIPT_LINES];
	size_t n;	       /* lines parsed */
	size_t next;	       /* next line to run */
	uint64_t due_us;       /* when line[next] runs, on the sim clock */
	bool muting;	       /* a mute line is in force */
	uint64_t mute_end_us;  /* until then */
	bool sticking;	       /* a stuck line is in force */
	uint64_t stuck_end_us; /* until then */
	uint32_t errors;       /* finger commands the sim refused */
};

int sim_script_parse(struct sim_script *sc, const char *text, size_t len,
    size_t *bad_line);
void sim_script_start(struct sim_script *sc, const struct gt911_sim *s);
size_t sim_script_run(struct sim_script *sc, struct gt911_sim *s);
bool sim_script_done(const struct sim_script *sc);

#endif /* GT911_SCRIPT_H */
