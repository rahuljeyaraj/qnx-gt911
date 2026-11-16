/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/* Scenario player for the simulated GT911; the format is in gt911_script.h. */

#include <errno.h>
#include <string.h>

#include "gt911_script.h"

#define MAX_TOKENS 5 /* delay, command, up to three arguments */

static const struct {
	const char *name;
	enum sim_cmd cmd;
	unsigned int nargs;
	uint32_t max[3];
} cmds[] = {
	{ "down", SIM_CMD_DOWN, 3, { 255, 65535, 65535 } },
	{ "move", SIM_CMD_MOVE, 3, { 255, 65535, 65535 } },
	{ "up", SIM_CMD_UP, 1, { 255, 0, 0 } },
	{ "esd", SIM_CMD_ESD, 0, { 0, 0, 0 } },
	{ "mute", SIM_CMD_MUTE, 1, { SIM_SCRIPT_MAX_MS, 0, 0 } },
	{ "nack", SIM_CMD_NACK, 1, { SIM_SCRIPT_MAX_N, 0, 0 } },
	{ "stuck", SIM_CMD_STUCK, 1, { SIM_SCRIPT_MAX_MS, 0, 0 } },
	{ "storm", SIM_CMD_STORM, 1, { SIM_SCRIPT_MAX_N, 0, 0 } },
	{ "sda", SIM_CMD_SDA, 0, { 0, 0, 0 } },
	{ "bad", SIM_CMD_BAD, 0, { 0, 0, 0 } },
	{ "loop", SIM_CMD_LOOP, 0, { 0, 0, 0 } },
};

struct token {
	const char *p;
	size_t len;
};

/* Parses a decimal number of at most max. Returns false if it is not one. */
static bool
parse_num(const struct token *t, uint32_t max, uint32_t *out)
{
	uint32_t d, v;
	size_t i;

	if (t->len == 0)
		return (false);
	v = 0;
	for (i = 0; i < t->len; i++) {
		if (t->p[i] < '0' || t->p[i] > '9')
			return (false);
		d = (uint32_t)(t->p[i] - '0');
		if (v > (max - d) / 10)
			return (false);
		v = v * 10 + d;
	}
	*out = v;
	return (true);
}

/*
 * Splits the line [p, end) into tokens, up to a "#". Returns the number
 * of tokens, or MAX_TOKENS + 1 if there are too many.
 */
static size_t
split(const char *p, const char *end, struct token *tok)
{
	size_t n;

	n = 0;
	for (;;) {
		while (p < end && (*p == ' ' || *p == '\t' || *p == '\r'))
			p++;
		if (p == end || *p == '#')
			return (n);
		if (n == MAX_TOKENS)
			return (MAX_TOKENS + 1);
		tok[n].p = p;
		while (p < end && *p != ' ' && *p != '\t' && *p != '\r' &&
		    *p != '#')
			p++;
		tok[n].len = (size_t)(p - tok[n].p);
		n++;
	}
}

static bool
parse_line(const struct token *tok, size_t ntok, struct sim_line *l)
{
	size_t i, k;

	if (ntok < 2 || !parse_num(&tok[0], SIM_SCRIPT_MAX_MS, &l->delay_ms))
		return (false);
	for (i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++)
		if (strlen(cmds[i].name) == tok[1].len &&
		    memcmp(cmds[i].name, tok[1].p, tok[1].len) == 0)
			break;
	if (i == sizeof(cmds) / sizeof(cmds[0]) || ntok != 2 + cmds[i].nargs)
		return (false);
	l->cmd = cmds[i].cmd;
	memset(l->arg, 0, sizeof(l->arg));
	for (k = 0; k < cmds[i].nargs; k++)
		if (!parse_num(&tok[2 + k], cmds[i].max[k], &l->arg[k]))
			return (false);
	return (true);
}

/*
 * Parses the len bytes of text into sc and readies it to start. Returns 0,
 * EINVAL for a line that is not a command (its number, from 1, goes to
 * *bad_line), or E2BIG for more than SIM_SCRIPT_LINES commands. A loop
 * must come after some delay, so that playing it takes time.
 */
int
sim_script_parse(struct sim_script *sc, const char *text, size_t len,
    size_t *bad_line)
{
	struct token tok[MAX_TOKENS];
	const char *p, *end, *eol;
	uint64_t total_ms;
	size_t lineno, ntok;

	memset(sc, 0, sizeof(*sc));
	p = text;
	end = text + len;
	lineno = 0;
	total_ms = 0;
	while (p < end) {
		lineno++;
		eol = memchr(p, '\n', (size_t)(end - p));
		if (eol == NULL)
			eol = end;
		ntok = split(p, eol, tok);
		p = eol < end ? eol + 1 : end;
		if (ntok == 0)
			continue;
		*bad_line = lineno;
		if (sc->n == SIM_SCRIPT_LINES)
			return (E2BIG);
		if (!parse_line(tok, ntok, &sc->line[sc->n]))
			return (EINVAL);
		total_ms += sc->line[sc->n].delay_ms;
		if (sc->line[sc->n].cmd == SIM_CMD_LOOP && total_ms == 0)
			return (EINVAL);
		sc->n++;
	}
	*bad_line = 0;
	return (0);
}

/* Starts playing from the first line, timed from the sim's clock now. */
void
sim_script_start(struct sim_script *sc, const struct gt911_sim *s)
{
	sc->next = 0;
	sc->muting = false;
	sc->sticking = false;
	sc->errors = 0;
	sc->due_us = s->now_us;
	if (sc->n > 0)
		sc->due_us += (uint64_t)sc->line[0].delay_ms * 1000;
}

static void
run_line(struct sim_script *sc, struct gt911_sim *s, const struct sim_line *l)
{
	int error;

	error = 0;
	switch (l->cmd) {
	case SIM_CMD_DOWN:
		error = sim_finger_down(s, (uint8_t)l->arg[0],
		    (uint16_t)l->arg[1], (uint16_t)l->arg[2]);
		break;
	case SIM_CMD_MOVE:
		error = sim_finger_move(s, (uint8_t)l->arg[0],
		    (uint16_t)l->arg[1], (uint16_t)l->arg[2]);
		break;
	case SIM_CMD_UP:
		error = sim_finger_up(s, (uint8_t)l->arg[0]);
		break;
	case SIM_CMD_ESD:
		sim_fault_esd(s);
		break;
	case SIM_CMD_MUTE:
		sim_fault_mute(s, true);
		sc->muting = true;
		sc->mute_end_us = sc->due_us + (uint64_t)l->arg[0] * 1000;
		break;
	case SIM_CMD_NACK:
		sim_fault_nack(s, l->arg[0]);
		break;
	case SIM_CMD_STUCK:
		sim_fault_int_stuck(s, true);
		sc->sticking = true;
		sc->stuck_end_us = sc->due_us + (uint64_t)l->arg[0] * 1000;
		break;
	case SIM_CMD_STORM:
		sim_fault_int_storm(s, l->arg[0]);
		break;
	case SIM_CMD_SDA:
		sim_fault_sda_stuck(s);
		break;
	case SIM_CMD_BAD:
		sim_fault_bad_count(s);
		break;
	case SIM_CMD_LOOP:
		break;
	}
	if (error != 0)
		sc->errors++;
}

/*
 * Runs every line that is due on the sim's clock and ends the mute and
 * stuck periods that are over. Each line is timed from when the previous
 * one was due, so a late call does not shift the rest of the script. At
 * most SIM_SCRIPT_LINES lines run per call, so a looping script cannot
 * hold up the caller. Returns the number of lines run.
 */
size_t
sim_script_run(struct sim_script *sc, struct gt911_sim *s)
{
	const struct sim_line *l;
	size_t ran;

	ran = 0;
	while (ran < SIM_SCRIPT_LINES && sc->next < sc->n &&
	    s->now_us >= sc->due_us) {
		l = &sc->line[sc->next];
		run_line(sc, s, l);
		ran++;
		sc->next = l->cmd == SIM_CMD_LOOP ? 0 : sc->next + 1;
		if (sc->next < sc->n)
			sc->due_us += (uint64_t)sc->line[sc->next].delay_ms *
			    1000;
	}
	if (sc->muting && s->now_us >= sc->mute_end_us) {
		sim_fault_mute(s, false);
		sc->muting = false;
	}
	if (sc->sticking && s->now_us >= sc->stuck_end_us) {
		sim_fault_int_stuck(s, false);
		sc->sticking = false;
	}
	return (ran);
}

/* True once every line has run and no fault period is still in force. */
bool
sim_script_done(const struct sim_script *sc)
{
	return (sc->next >= sc->n && !sc->muting && !sc->sticking);
}
