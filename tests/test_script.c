/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/* Tests for the scenario parser and player in sim/gt911_script.c. */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "gt911_script.h"
#include "gt911_sim.h"
#include "t.h"

static struct gt911_sim sim;
static struct sim_script sc;

static int
parse(const char *text, size_t *bad_line)
{
	return (sim_script_parse(&sc, text, strlen(text), bad_line));
}

/* A running chip, 0.1 s after a reset that meets the PG minimums. */
static void
setup(void)
{
	sim_init(&sim);
	sim_int_pin(&sim, SIM_PIN_LOW);
	sim_delay_us(&sim, 1000);
	sim_rst_pin(&sim, false);
	sim_delay_us(&sim, 10000);
	sim_delay_us(&sim, 50000);
	sim_int_pin(&sim, SIM_PIN_INPUT);
	sim_delay_us(&sim, 50000);
}

static void
advance_ms(uint32_t ms)
{
	sim_delay_us(&sim, ms * 1000);
}

static void
test_parse(void)
{
	static const char text[] = "# two fingers\r\n"
				   "\n"
				   "0 down 1 100 200\r\n"
				   "  20\tmove 1 65535 0   # far right\n"
				   "5 up 1\n"
				   "0 esd\n"
				   "1 mute 30\n"
				   "1 nack 2\n"
				   "1 stuck 40\n"
				   "1 storm 1000\n"
				   "1 sda\n"
				   "1 bad\n"
				   "1 loop";
	size_t bad;

	if (!T_EQ_U32(parse(text, &bad), 0)) {
		t_diag("line %zu", bad);
		return;
	}
	T_EQ_U32(sc.n, 11);
	T_EQ_U32(sc.line[0].delay_ms, 0);
	T_EQ_U32(sc.line[0].cmd, SIM_CMD_DOWN);
	T_EQ_U32(sc.line[0].arg[0], 1);
	T_EQ_U32(sc.line[0].arg[1], 100);
	T_EQ_U32(sc.line[0].arg[2], 200);
	T_EQ_U32(sc.line[1].delay_ms, 20);
	T_EQ_U32(sc.line[1].cmd, SIM_CMD_MOVE);
	T_EQ_U32(sc.line[1].arg[1], 65535);
	T_EQ_U32(sc.line[2].cmd, SIM_CMD_UP);
	T_EQ_U32(sc.line[3].cmd, SIM_CMD_ESD);
	T_EQ_U32(sc.line[4].cmd, SIM_CMD_MUTE);
	T_EQ_U32(sc.line[4].arg[0], 30);
	T_EQ_U32(sc.line[5].cmd, SIM_CMD_NACK);
	T_EQ_U32(sc.line[6].cmd, SIM_CMD_STUCK);
	T_EQ_U32(sc.line[7].cmd, SIM_CMD_STORM);
	T_EQ_U32(sc.line[7].arg[0], 1000);
	T_EQ_U32(sc.line[8].cmd, SIM_CMD_SDA);
	T_EQ_U32(sc.line[9].cmd, SIM_CMD_BAD);
	T_EQ_U32(sc.line[10].cmd, SIM_CMD_LOOP);
}

static void
test_parse_errors(void)
{
	static const struct {
		const char *text;
		int error;
		size_t line;
	} c[] = {
		{ "0 jump\n", EINVAL, 1 },
		{ "\n# x\n0 down 1 2\n", EINVAL, 3 },
		{ "0 down 1 2 3 4\n", EINVAL, 1 },
		{ "0 up 256\n", EINVAL, 1 },
		{ "0 move 1 65536 0\n", EINVAL, 1 },
		{ "0 up -1\n", EINVAL, 1 },
		{ "0 up 1x\n", EINVAL, 1 },
		{ "x up 1\n", EINVAL, 1 },
		{ "3600001 esd\n", EINVAL, 1 },
		{ "0 storm 1001\n", EINVAL, 1 },
		{ "0 nack 99999999999\n", EINVAL, 1 },
		{ "0 esd 1\n", EINVAL, 1 },
		{ "esd\n", EINVAL, 1 },
		{ "0\n", EINVAL, 1 },
		{ "0 down 1 2 3\n0 loop\n", EINVAL, 2 },
	};
	size_t bad, i;

	for (i = 0; i < T_NCASES(c); i++) {
		bad = 0;
		if (!T_EQ_U32(parse(c[i].text, &bad), c[i].error) ||
		    !T_EQ_U32(bad, c[i].line))
			t_diag("case %zu", i);
	}
}

static void
test_parse_too_long(void)
{
	char text[(SIM_SCRIPT_LINES + 1) * 8];
	size_t bad, i, len;

	len = 0;
	for (i = 0; i < SIM_SCRIPT_LINES + 1; i++)
		len += (size_t)snprintf(text + len, sizeof(text) - len,
		    "1 esd\n");
	T_EQ_U32(sim_script_parse(&sc, text, len, &bad), E2BIG);
	T_EQ_U32(bad, SIM_SCRIPT_LINES + 1);
	T_EQ_U32(sim_script_parse(&sc, text, len - 6, &bad), 0);
	T_EQ_U32(sc.n, SIM_SCRIPT_LINES);
}

static void
test_empty(void)
{
	size_t bad;

	setup();
	T_EQ_U32(parse("# nothing\n\n", &bad), 0);
	sim_script_start(&sc, &sim);
	T_ASSERT(sim_script_done(&sc));
	T_EQ_U32(sim_script_run(&sc, &sim), 0);
}

static void
test_play_timing(void)
{
	size_t bad;

	setup();
	T_EQ_U32(parse("5 down 0 100 200\n10 move 0 110 210\n10 up 0\n", &bad),
	    0);
	sim_script_start(&sc, &sim);
	advance_ms(4);
	T_EQ_U32(sim_script_run(&sc, &sim), 0);
	advance_ms(1);
	T_EQ_U32(sim_script_run(&sc, &sim), 1);
	T_ASSERT(sim.finger[0].down);
	T_EQ_U32(sim.finger[0].x, 100);
	advance_ms(9);
	T_EQ_U32(sim_script_run(&sc, &sim), 0);
	advance_ms(1);
	T_EQ_U32(sim_script_run(&sc, &sim), 1);
	T_EQ_U32(sim.finger[0].x, 110);
	T_EQ_U32(sim.finger[0].y, 210);
	T_ASSERT(!sim_script_done(&sc));
	advance_ms(10);
	T_EQ_U32(sim_script_run(&sc, &sim), 1);
	T_ASSERT(!sim.finger[0].down);
	T_ASSERT(sim_script_done(&sc));
	T_EQ_U32(sc.errors, 0);
}

/* A late call runs everything that is due, and keeps the schedule. */
static void
test_play_late(void)
{
	size_t bad;

	setup();
	T_EQ_U32(parse("5 down 0 1 1\n10 up 0\n10 down 1 2 2\n", &bad), 0);
	sim_script_start(&sc, &sim);
	advance_ms(17);
	T_EQ_U32(sim_script_run(&sc, &sim), 2);
	advance_ms(7);
	T_EQ_U32(sim_script_run(&sc, &sim), 0);
	advance_ms(1);
	T_EQ_U32(sim_script_run(&sc, &sim), 1);
	T_ASSERT(sim.finger[0].down);
	T_EQ_U32(sim.finger[0].id, 1);
}

static void
test_play_mute_stuck(void)
{
	size_t bad;
	uint8_t w[2] = { 0x81, 0x40 }, id[4];

	setup();
	T_EQ_U32(parse("0 mute 20\n0 stuck 30\n", &bad), 0);
	sim_script_start(&sc, &sim);
	T_EQ_U32(sim_script_run(&sc, &sim), 2);
	T_EQ_U32(sim_xfer(&sim, SIM_ADDR_LOW, w, 2, id, 4), EIO);
	T_ASSERT(sim.int_stuck);
	advance_ms(19);
	sim_script_run(&sc, &sim);
	T_ASSERT(sim.mute);
	advance_ms(1);
	sim_script_run(&sc, &sim);
	T_ASSERT(!sim.mute);
	T_EQ_U32(sim_xfer(&sim, SIM_ADDR_LOW, w, 2, id, 4), 0);
	T_ASSERT(sim.int_stuck);
	T_ASSERT(!sim_script_done(&sc));
	advance_ms(10);
	sim_script_run(&sc, &sim);
	T_ASSERT(!sim.int_stuck);
	T_ASSERT(sim_script_done(&sc));
}

static void
test_play_faults(void)
{
	size_t bad;
	uint8_t w[3] = { 0x80, 0x41, 0xaa }, v;

	setup();
	T_EQ_U32(sim_xfer(&sim, SIM_ADDR_LOW, w, 3, NULL, 0), 0);
	T_EQ_U32(parse("0 esd\n0 nack 3\n0 storm 4\n0 bad\n0 sda\n", &bad), 0);
	sim_script_start(&sc, &sim);
	T_EQ_U32(sim_script_run(&sc, &sim), 5);
	T_EQ_U32(sim.reg[0x8041 - SIM_REG_BASE], 0);
	T_EQ_U32(sim.nack_next, 3);
	T_EQ_U32(sim.cnt.int_edges, 4);
	T_ASSERT(sim.bad_count);
	T_ASSERT(sim.sda_stuck);
	T_EQ_U32(sim_xfer(&sim, SIM_ADDR_LOW, w, 2, &v, 1), EIO);
}

static void
test_play_loop(void)
{
	size_t bad;

	setup();
	T_EQ_U32(parse("10 down 0 1 1\n10 up 0\n0 loop\n", &bad), 0);
	sim_script_start(&sc, &sim);
	advance_ms(10);
	T_EQ_U32(sim_script_run(&sc, &sim), 1);
	advance_ms(10);
	T_EQ_U32(sim_script_run(&sc, &sim), 2);
	T_ASSERT(!sim.finger[0].down);
	T_ASSERT(!sim_script_done(&sc));
	advance_ms(10);
	T_EQ_U32(sim_script_run(&sc, &sim), 1);
	T_ASSERT(sim.finger[0].down);
	T_EQ_U32(sc.errors, 0);
}

/* However far behind the caller is, one call runs a bounded number. */
static void
test_play_bounded(void)
{
	size_t bad;

	setup();
	T_EQ_U32(parse("1 bad\n0 loop\n", &bad), 0);
	sim_script_start(&sc, &sim);
	advance_ms(10000);
	T_EQ_U32(sim_script_run(&sc, &sim), SIM_SCRIPT_LINES);
}

static void
test_play_errors(void)
{
	size_t bad;

	setup();
	T_EQ_U32(parse("0 up 3\n0 down 1 0 0\n0 down 1 0 0\n", &bad), 0);
	sim_script_start(&sc, &sim);
	T_EQ_U32(sim_script_run(&sc, &sim), 3);
	T_EQ_U32(sc.errors, 2);
}

static const struct t_case cases[] = {
	T_CASE(test_parse),
	T_CASE(test_parse_errors),
	T_CASE(test_parse_too_long),
	T_CASE(test_empty),
	T_CASE(test_play_timing),
	T_CASE(test_play_late),
	T_CASE(test_play_mute_stuck),
	T_CASE(test_play_faults),
	T_CASE(test_play_loop),
	T_CASE(test_play_bounded),
	T_CASE(test_play_errors),
};

int
main(void)
{
	return (t_main(cases, T_NCASES(cases)));
}
