/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Tests for the simulated GT911 on its own, against the GT911 Programming
 * Guide (PG): address selection and its minimum times, configuration
 * rules, the report layout and the INT behaviour. The expected bytes were
 * worked out from the PG, independently of the simulator.
 */

#include <errno.h>
#include <string.h>

#include "gt911_sim.h"
#include "t.h"

static struct gt911_sim sim;

static int
rd_at(uint8_t addr, uint16_t a, uint8_t *buf, size_t len)
{
	uint8_t w[2] = { a >> 8, a & 0xff };

	return (sim_xfer(&sim, addr, w, sizeof(w), buf, len));
}

static int
rd(uint16_t a, uint8_t *buf, size_t len)
{
	return (rd_at(SIM_ADDR_LOW, a, buf, len));
}

static int
wr(uint16_t a, const uint8_t *data, size_t len)
{
	uint8_t w[2 + 200];

	w[0] = a >> 8;
	w[1] = a & 0xff;
	memcpy(w + 2, data, len);
	return (sim_xfer(&sim, SIM_ADDR_LOW, w, 2 + len, NULL, 0));
}

static int
wr8(uint16_t a, uint8_t v)
{
	return (wr(a, &v, 1));
}

/*
 * A reset with every PG minimum met with margin: INT at the address level
 * 1 ms before release, held 10 ms, low 50 ms, then 50 ms as an input.
 */
static void
start(enum sim_pin level)
{
	sim_rst_pin(&sim, true);
	sim_int_pin(&sim, level);
	sim_delay_us(&sim, 1000);
	sim_rst_pin(&sim, false);
	sim_delay_us(&sim, 10000);
	sim_int_pin(&sim, SIM_PIN_LOW);
	sim_delay_us(&sim, 50000);
	sim_int_pin(&sim, SIM_PIN_INPUT);
	sim_delay_us(&sim, 50000);
}

static void
setup(void)
{
	sim_init(&sim);
	start(SIM_PIN_LOW);
}

static void
make_cfg(uint8_t *cfg, uint8_t version, uint16_t x_max, uint16_t y_max,
    uint8_t touch_num, uint8_t sw1, uint8_t chksum)
{
	memset(cfg, 0, SIM_CFG_LEN + 1);
	cfg[0] = version;
	cfg[1] = x_max & 0xff;
	cfg[2] = x_max >> 8;
	cfg[3] = y_max & 0xff;
	cfg[4] = y_max >> 8;
	cfg[5] = touch_num;
	cfg[6] = sw1;
	cfg[SIM_CFG_LEN] = chksum;
}

/* Writes a whole configuration block in one transfer, as a host would. */
static int
write_cfg(const uint8_t *cfg, uint8_t fresh)
{
	uint8_t blk[SIM_CFG_LEN + 2];

	memcpy(blk, cfg, SIM_CFG_LEN + 1);
	blk[SIM_CFG_LEN + 1] = fresh;
	return (wr(0x8047, blk, sizeof(blk)));
}

static void
expect_cfg_start(const uint8_t *first7, uint8_t chksum)
{
	uint8_t buf[SIM_CFG_LEN + 2];

	if (!T_EQ_U32(rd(0x8047, buf, sizeof(buf)), 0))
		return;
	T_EQ_BYTES(buf, first7, 7);
	T_EQ_U32(buf[SIM_CFG_LEN], chksum);
	T_EQ_U32(buf[SIM_CFG_LEN + 1], 0);
}

static void
test_starts_in_reset(void)
{
	uint8_t id[4];

	sim_init(&sim);
	T_ASSERT(!sim_running(&sim));
	T_EQ_U32(rd(0x8140, id, sizeof(id)), EIO);
	T_EQ_U32(sim.cnt.nacks, 1);
}

static void
test_address_low(void)
{
	uint8_t id[4];

	setup();
	T_EQ_U32(sim.cnt.timing_violations, 0);
	T_EQ_U32(sim.cnt.addr_undefined, 0);
	T_EQ_U32(rd_at(SIM_ADDR_HIGH, 0x8140, id, sizeof(id)), EIO);
	if (T_EQ_U32(rd_at(SIM_ADDR_LOW, 0x8140, id, sizeof(id)), 0))
		T_EQ_BYTES(id, (const uint8_t *)"911", 4);
}

static void
test_address_high(void)
{
	uint8_t id[4];

	sim_init(&sim);
	start(SIM_PIN_HIGH);
	if (!T_EQ_U32(sim.cnt.timing_violations, 0))
		t_diag("%s", sim.violation);
	T_EQ_U32(rd_at(SIM_ADDR_LOW, 0x8140, id, sizeof(id)), EIO);
	T_EQ_U32(rd_at(SIM_ADDR_HIGH, 0x8140, id, sizeof(id)), 0);
}

static void
test_address_undefined(void)
{
	uint8_t id[4];

	sim_init(&sim);
	sim_rst_pin(&sim, true);
	sim_delay_us(&sim, 1000);
	sim_rst_pin(&sim, false);
	sim_delay_us(&sim, SIM_BOOT_US);
	T_EQ_U32(sim.cnt.addr_undefined, 1);
	T_EQ_U32(rd_at(SIM_ADDR_LOW, 0x8140, id, sizeof(id)), 0);
}

/*
 * A reset of a running chip with the given times in microseconds: RESET
 * low for rst_low, INT at level for setup before the release, then held
 * for hold, then low for low, then an input for cfg before a configuration
 * byte is written. Returns the number of timing violations it caused.
 */
static uint32_t
sequence(enum sim_pin level, uint32_t rst_low, uint32_t setup_us, uint32_t hold,
    uint32_t low, uint32_t cfg)
{
	uint32_t before;

	setup();
	before = sim.cnt.timing_violations;
	/* Let the configuration write through however early it comes. */
	sim.boot_us = 0;
	if (setup_us >= rst_low) {
		sim_int_pin(&sim, level);
		sim_delay_us(&sim, setup_us - rst_low);
		sim_rst_pin(&sim, true);
		sim_delay_us(&sim, rst_low);
	} else {
		sim_rst_pin(&sim, true);
		sim_delay_us(&sim, rst_low - setup_us);
		sim_int_pin(&sim, level);
		sim_delay_us(&sim, setup_us);
	}
	sim_rst_pin(&sim, false);
	sim_delay_us(&sim, hold);
	sim_int_pin(&sim, SIM_PIN_LOW);
	sim_delay_us(&sim, low);
	sim_int_pin(&sim, SIM_PIN_INPUT);
	sim_delay_us(&sim, cfg);
	wr8(0x8047, 'A');
	return (sim.cnt.timing_violations - before);
}

/* Each PG minimum broken on its own counts as exactly one violation. */
static void
test_timing_minimums(void)
{
	static const struct {
		const char *what;
		enum sim_pin level;
		uint32_t rst_low, setup_us, hold, low, cfg;
		uint32_t violations;
	} c[] = {
		{ "all at the minimum, low", SIM_PIN_LOW, 100, 100, 5000, 50000,
		    50000, 0 },
		{ "all at the minimum, high", SIM_PIN_HIGH, 100, 100, 5000,
		    50000, 50000, 0 },
		{ "RESET low too short", SIM_PIN_LOW, 99, 200, 5000, 50000,
		    50000, 1 },
		{ "INT set too late", SIM_PIN_LOW, 1000, 99, 5000, 50000, 50000,
		    1 },
		{ "INT changed in the hold time", SIM_PIN_HIGH, 1000, 1000,
		    4999, 50001, 50000, 1 },
		{ "INT low too short", SIM_PIN_LOW, 1000, 1000, 10000, 44999,
		    50000, 1 },
		{ "INT low too short after high", SIM_PIN_HIGH, 1000, 1000,
		    10000, 49999, 50000, 1 },
		{ "config too early", SIM_PIN_LOW, 1000, 1000, 10000, 50000,
		    49999, 1 },
	};
	uint32_t n;
	size_t i;

	for (i = 0; i < T_NCASES(c); i++) {
		n = sequence(c[i].level, c[i].rst_low, c[i].setup_us, c[i].hold,
		    c[i].low, c[i].cfg);
		if (!T_EQ_U32(n, c[i].violations))
			t_diag("case \"%s\": %s", c[i].what,
			    sim.violation != NULL ? sim.violation : "none");
	}
}

/* INT made an input straight from high counts, whatever the times. */
static void
test_timing_int_not_low(void)
{
	sim_init(&sim);
	sim_rst_pin(&sim, true);
	sim_int_pin(&sim, SIM_PIN_HIGH);
	sim_delay_us(&sim, 1000);
	sim_rst_pin(&sim, false);
	sim_delay_us(&sim, 60000);
	sim_int_pin(&sim, SIM_PIN_INPUT);
	T_EQ_U32(sim.cnt.timing_violations, 1);
}

static void
test_nack_until_boot(void)
{
	uint8_t id[4];

	sim_init(&sim);
	sim_rst_pin(&sim, true);
	sim_int_pin(&sim, SIM_PIN_LOW);
	sim_delay_us(&sim, 1000);
	T_EQ_U32(rd(0x8140, id, sizeof(id)), EIO);
	sim_rst_pin(&sim, false);
	sim_delay_us(&sim, SIM_BOOT_US - 1);
	T_EQ_U32(rd(0x8140, id, sizeof(id)), EIO);
	sim_delay_us(&sim, 1);
	T_EQ_U32(rd(0x8140, id, sizeof(id)), 0);
}

static void
test_id_block(void)
{
	static const uint8_t want[14] = { 0x39, 0x31, 0x31, 0x00, 0x60, 0x10,
		0x20, 0x03, 0xe0, 0x01, 0x00, 0x00, 0x00, 0x00 };
	uint8_t buf[14];

	setup();
	if (T_EQ_U32(rd(0x8140, buf, sizeof(buf)), 0))
		T_EQ_BYTES(buf, want, sizeof(want));
}

static const uint8_t cfg_800[7] = { 0x41, 0x20, 0x03, 0xe0, 0x01, 0x05, 0x01 };
static const uint8_t cfg_1024[7] = { 0x41, 0x00, 0x04, 0x58, 0x02, 0x05, 0x00 };

static void
test_default_config(void)
{
	setup();
	expect_cfg_start(cfg_800, 0xb5);
}

static void
test_cfg_taken(void)
{
	static const uint8_t res[4] = { 0x00, 0x04, 0x58, 0x02 };
	uint8_t cfg[SIM_CFG_LEN + 1], buf[4];

	setup();
	make_cfg(cfg, 'A', 1024, 600, 5, 0, 0x5c);
	T_EQ_U32(write_cfg(cfg, 1), 0);
	T_EQ_U32(sim.cnt.cfg_writes, 1);
	T_EQ_U32(sim.cnt.cfg_ignored, 0);
	T_EQ_U32(sim.cnt.timing_violations, 0);
	expect_cfg_start(cfg_1024, 0x5c);
	if (T_EQ_U32(rd(0x8146, buf, sizeof(buf)), 0))
		T_EQ_BYTES(buf, res, sizeof(res));
}

static void
test_cfg_bad_checksum(void)
{
	uint8_t cfg[SIM_CFG_LEN + 1];

	setup();
	make_cfg(cfg, 'A', 1024, 600, 5, 0, 0x5d);
	T_EQ_U32(write_cfg(cfg, 1), 0);
	T_EQ_U32(sim.cnt.cfg_writes, 0);
	T_EQ_U32(sim.cnt.cfg_ignored, 1);
	expect_cfg_start(cfg_800, 0xb5);
}

static void
test_cfg_lower_version(void)
{
	uint8_t cfg[SIM_CFG_LEN + 1];
	static const uint8_t cfg_b[7] = { 0x42, 0x20, 0x03, 0xe0, 0x01, 0x05,
		0x01 };

	setup();
	make_cfg(cfg, 'B', 800, 480, 5, 1, 0xb4);
	sim_set_config(&sim, cfg);
	make_cfg(cfg, 'A', 1024, 600, 5, 0, 0x5c);
	T_EQ_U32(write_cfg(cfg, 1), 0);
	T_EQ_U32(sim.cnt.cfg_writes, 0);
	T_EQ_U32(sim.cnt.cfg_ignored, 1);
	expect_cfg_start(cfg_b, 0xb4);
}

static void
test_cfg_same_contents(void)
{
	uint8_t cfg[SIM_CFG_LEN + 1];

	setup();
	make_cfg(cfg, 'A', 800, 480, 5, 1, 0xb5);
	T_EQ_U32(write_cfg(cfg, 1), 0);
	T_EQ_U32(sim.cnt.cfg_writes, 0);
	T_EQ_U32(sim.cnt.cfg_ignored, 1);
}

static void
test_cfg_version_zero(void)
{
	uint8_t cfg[SIM_CFG_LEN + 1];

	setup();
	make_cfg(cfg, 0, 1024, 600, 5, 0, 0x9d);
	T_EQ_U32(write_cfg(cfg, 1), 0);
	T_EQ_U32(sim.cnt.cfg_writes, 1);
	expect_cfg_start(cfg_1024, 0x5c);
}

/* Without Config_Fresh the chip keeps its configuration (PG 4.4). */
static void
test_cfg_needs_fresh(void)
{
	uint8_t cfg[SIM_CFG_LEN + 1];

	setup();
	make_cfg(cfg, 'A', 1024, 600, 5, 0, 0x5c);
	T_EQ_U32(write_cfg(cfg, 0), 0);
	T_EQ_U32(sim.cnt.cfg_writes, 0);
	start(SIM_PIN_LOW);
	expect_cfg_start(cfg_800, 0xb5);
}

static void
test_flash_kept(void)
{
	uint8_t cfg[SIM_CFG_LEN + 1], v;

	setup();
	make_cfg(cfg, 'A', 1024, 600, 5, 0, 0x5c);
	T_EQ_U32(write_cfg(cfg, 1), 0);
	start(SIM_PIN_LOW);
	expect_cfg_start(cfg_1024, 0x5c);

	T_EQ_U32(wr8(0x8041, 0xaa), 0);
	sim_fault_esd(&sim);
	if (T_EQ_U32(rd(0x8041, &v, 1), 0))
		T_EQ_U32(v, 0);
	expect_cfg_start(cfg_1024, 0x5c);
}

static void
test_esd_register(void)
{
	uint8_t v;

	setup();
	if (T_EQ_U32(rd(0x8041, &v, 1), 0))
		T_EQ_U32(v, 0);
	T_EQ_U32(wr8(0x8041, 0xaa), 0);
	if (T_EQ_U32(rd(0x8041, &v, 1), 0))
		T_EQ_U32(v, 0xaa);
}

static void
expect_report(const uint8_t *want, size_t len)
{
	uint8_t buf[41], full[41];

	memset(full, 0, sizeof(full));
	memcpy(full, want, len);
	if (T_EQ_U32(rd(0x814e, buf, sizeof(buf)), 0))
		T_EQ_BYTES(buf, full, sizeof(full));
}

static void
test_report_one_point(void)
{
	static const uint8_t want[] = { 0x81, 0x00, 0x90, 0x01, 0xf0, 0x00,
		0x20, 0x00, 0x00 };

	setup();
	T_EQ_U32(sim_finger_down(&sim, 0, 400, 240), 0);
	sim_scan(&sim);
	expect_report(want, sizeof(want));
	T_EQ_U32(sim.cnt.reports, 1);
	T_EQ_U32(sim.cnt.int_edges, 1);
}

static void
test_report_two_points(void)
{
	static const uint8_t want[] = { 0x82, 0x00, 0x0a, 0x00, 0x14, 0x00,
		0x10, 0x00, 0x00, 0x01, 0x16, 0x03, 0xd6, 0x01, 0x12, 0x00,
		0x00 };

	setup();
	sim_finger_down(&sim, 0, 10, 20);
	sim_finger_size(&sim, 0, 16);
	sim_finger_down(&sim, 1, 790, 470);
	sim_finger_size(&sim, 1, 18);
	sim_scan(&sim);
	expect_report(want, sizeof(want));
}

static void
test_report_five_points(void)
{
	static const uint8_t want[41] = { 0x85, 0x04, 0x32, 0x00, 0x1e, 0x00,
		0x14, 0x00, 0x00, 0x03, 0x96, 0x00, 0x5a, 0x00, 0x15, 0x00,
		0x00, 0x02, 0xfa, 0x00, 0x96, 0x00, 0x16, 0x00, 0x00, 0x01,
		0x5e, 0x01, 0xd2, 0x00, 0x17, 0x00, 0x00, 0x00, 0xc2, 0x01,
		0x0e, 0x01, 0x18, 0x00, 0x00 };
	uint8_t i;

	setup();
	for (i = 0; i < 5; i++) {
		sim_finger_down(&sim, 4 - i, 50 + 100 * i, 30 + 60 * i);
		sim_finger_size(&sim, 4 - i, 20 + i);
	}
	sim_scan(&sim);
	expect_report(want, sizeof(want));
}

/* Touch_Number limits the points in a report (PG 3.2). */
static void
test_touch_number(void)
{
	uint8_t cfg[SIM_CFG_LEN + 1], st;

	setup();
	make_cfg(cfg, 'A', 800, 480, 2, 1, 0xb8);
	sim_set_config(&sim, cfg);
	sim_finger_down(&sim, 0, 1, 1);
	sim_finger_down(&sim, 1, 2, 2);
	sim_finger_down(&sim, 2, 3, 3);
	sim_scan(&sim);
	if (T_EQ_U32(rd(0x814e, &st, 1), 0))
		T_EQ_U32(st, 0x82);
}

/* An uncleared report is announced again, not replaced (PG 5). */
static void
test_repulse(void)
{
	uint8_t buf[9];

	setup();
	sim_finger_down(&sim, 0, 100, 100);
	sim_scan(&sim);
	sim_finger_move(&sim, 0, 200, 200);
	sim_scan(&sim);
	T_EQ_U32(sim.cnt.reports, 1);
	T_EQ_U32(sim.cnt.repulses, 1);
	T_EQ_U32(sim.cnt.int_edges, 2);
	if (T_EQ_U32(rd(0x814e, buf, sizeof(buf)), 0))
		T_EQ_U32(buf[2] | buf[3] << 8, 100);

	T_EQ_U32(wr8(0x814e, 0), 0);
	T_EQ_U32(sim.cnt.status_clears, 1);
	sim_scan(&sim);
	T_EQ_U32(sim.cnt.reports, 2);
	if (T_EQ_U32(rd(0x814e, buf, sizeof(buf)), 0))
		T_EQ_U32(buf[2] | buf[3] << 8, 200);
}

static void
test_release_frame(void)
{
	uint8_t st;

	setup();
	sim_finger_down(&sim, 0, 100, 100);
	sim_scan(&sim);
	wr8(0x814e, 0);
	sim_finger_up(&sim, 0);
	sim_scan(&sim);
	if (T_EQ_U32(rd(0x814e, &st, 1), 0))
		T_EQ_U32(st, 0x80);
	wr8(0x814e, 0);
	sim_scan(&sim);
	if (T_EQ_U32(rd(0x814e, &st, 1), 0))
		T_EQ_U32(st, 0);
	T_EQ_U32(sim.cnt.reports, 2);
	T_EQ_U32(sim.cnt.int_edges, 2);
}

static void
test_idle(void)
{
	uint8_t st;

	setup();
	sim_scan(&sim);
	sim_scan(&sim);
	T_EQ_U32(sim.cnt.scans, 2);
	T_EQ_U32(sim.cnt.reports, 0);
	T_EQ_U32(sim.cnt.int_edges, 0);
	if (T_EQ_U32(rd(0x814e, &st, 1), 0))
		T_EQ_U32(st, 0);
}

static void
test_int_level(void)
{
	uint8_t cfg[SIM_CFG_LEN + 1];

	/* Falling edge: idle high, low for a report. */
	setup();
	T_ASSERT(sim_int_level(&sim));
	sim_finger_down(&sim, 0, 1, 1);
	sim_scan(&sim);
	T_ASSERT(!sim_int_level(&sim));
	wr8(0x814e, 0);
	sim_finger_up(&sim, 0);
	sim_scan(&sim);
	wr8(0x814e, 0);
	sim_scan(&sim);
	T_ASSERT(sim_int_level(&sim));

	/* Rising edge: idle low, high for a report. */
	make_cfg(cfg, 'A', 1024, 600, 5, 0, 0x5c);
	sim_set_config(&sim, cfg);
	T_ASSERT(!sim_int_level(&sim));
	sim_finger_down(&sim, 0, 1, 1);
	sim_scan(&sim);
	T_ASSERT(sim_int_level(&sim));

	/* A level the host drives wins. */
	sim_int_pin(&sim, SIM_PIN_LOW);
	T_ASSERT(!sim_int_level(&sim));
}

static void
test_fault_nack(void)
{
	uint8_t v;

	setup();
	sim_fault_nack(&sim, 2);
	T_EQ_U32(rd(0x8041, &v, 1), EIO);
	T_EQ_U32(rd(0x8041, &v, 1), EIO);
	T_EQ_U32(rd(0x8041, &v, 1), 0);
	T_EQ_U32(sim.cnt.nacks, 2);
}

static void
test_fault_mute(void)
{
	uint8_t v;

	setup();
	sim_fault_mute(&sim, true);
	T_EQ_U32(rd(0x8041, &v, 1), EIO);
	sim_finger_down(&sim, 0, 1, 1);
	sim_scan(&sim);
	T_EQ_U32(sim.cnt.scans, 0);
	T_ASSERT(!sim_int_level(&sim));
	sim_fault_mute(&sim, false);
	T_EQ_U32(rd(0x8041, &v, 1), 0);
}

static void
test_fault_sda_stuck(void)
{
	uint8_t v;

	setup();
	sim_fault_sda_stuck(&sim);
	T_EQ_U32(rd(0x8041, &v, 1), EIO);
	sim_delay_us(&sim, 1000000);
	T_EQ_U32(rd(0x8041, &v, 1), EIO);
	start(SIM_PIN_LOW);
	T_EQ_U32(rd(0x8041, &v, 1), 0);
}

static void
test_fault_int_stuck(void)
{
	uint8_t st;

	setup();
	sim_fault_int_stuck(&sim, true);
	sim_finger_down(&sim, 0, 1, 1);
	sim_scan(&sim);
	T_EQ_U32(sim.cnt.reports, 1);
	T_EQ_U32(sim.cnt.int_edges, 0);
	if (T_EQ_U32(rd(0x814e, &st, 1), 0))
		T_EQ_U32(st, 0x81);
}

static void
test_fault_int_storm(void)
{
	uint8_t st;

	setup();
	sim_fault_int_storm(&sim, 5);
	T_EQ_U32(sim.cnt.int_edges, 5);
	if (T_EQ_U32(rd(0x814e, &st, 1), 0))
		T_EQ_U32(st, 0);
}

static void
test_fault_bad_count(void)
{
	uint8_t st;

	setup();
	sim_fault_bad_count(&sim);
	sim_finger_down(&sim, 0, 1, 1);
	sim_scan(&sim);
	if (T_EQ_U32(rd(0x814e, &st, 1), 0))
		T_EQ_U32(st, 0x87);
	wr8(0x814e, 0);
	sim_scan(&sim);
	if (T_EQ_U32(rd(0x814e, &st, 1), 0))
		T_EQ_U32(st, 0x81);
}

static void
test_fault_int_open(void)
{
	uint8_t v;

	sim_init(&sim);
	sim_fault_int_open(&sim, true);
	start(SIM_PIN_HIGH);
	T_EQ_U32(sim.cnt.addr_undefined, 1);
	T_EQ_U32(rd_at(SIM_ADDR_LOW, 0x8041, &v, 1), 0);
	sim_finger_down(&sim, 0, 1, 1);
	sim_scan(&sim);
	T_EQ_U32(sim.cnt.reports, 1);
	T_EQ_U32(sim.cnt.int_edges, 0);
}

static void
test_set_product(void)
{
	uint8_t id[4];

	setup();
	sim_set_product(&sim, "9110");
	if (T_EQ_U32(rd(0x8140, id, sizeof(id)), 0))
		T_EQ_BYTES(id, (const uint8_t *)"9110", 4);
}

static void
test_register_access(void)
{
	static const uint8_t three[3] = { 0x00, 0xaa, 0x55 };
	uint8_t buf[2], v;

	setup();
	/* The address moves on during a write and a read (PG 2.1, 2.2). */
	T_EQ_U32(wr(0x8040, three, sizeof(three)), 0);
	if (T_EQ_U32(rd(0x8041, &v, 1), 0))
		T_EQ_U32(v, 0xaa);
	T_EQ_U32(rd(0x8140, buf, 2), 0);
	if (T_EQ_U32(sim_xfer(&sim, SIM_ADDR_LOW, NULL, 0, buf, 2), 0))
		T_EQ_BYTES(buf, (const uint8_t *)"1\0", 2);

	/* Identification is read-only; unknown registers read 0. */
	T_EQ_U32(wr8(0x8140, 'X'), 0);
	if (T_EQ_U32(rd(0x8140, &v, 1), 0))
		T_EQ_U32(v, '9');
	if (T_EQ_U32(rd(0x9000, &v, 1), 0))
		T_EQ_U32(v, 0);

	/* One byte cannot hold a register address. */
	T_EQ_U32(sim_xfer(&sim, SIM_ADDR_LOW, three, 1, NULL, 0), EINVAL);
	T_EQ_U32(sim.cnt.bad_xfers, 1);
}

static const struct t_case cases[] = {
	T_CASE(test_starts_in_reset),
	T_CASE(test_address_low),
	T_CASE(test_address_high),
	T_CASE(test_address_undefined),
	T_CASE(test_timing_minimums),
	T_CASE(test_timing_int_not_low),
	T_CASE(test_nack_until_boot),
	T_CASE(test_id_block),
	T_CASE(test_default_config),
	T_CASE(test_cfg_taken),
	T_CASE(test_cfg_bad_checksum),
	T_CASE(test_cfg_lower_version),
	T_CASE(test_cfg_same_contents),
	T_CASE(test_cfg_version_zero),
	T_CASE(test_cfg_needs_fresh),
	T_CASE(test_flash_kept),
	T_CASE(test_esd_register),
	T_CASE(test_report_one_point),
	T_CASE(test_report_two_points),
	T_CASE(test_report_five_points),
	T_CASE(test_touch_number),
	T_CASE(test_repulse),
	T_CASE(test_release_frame),
	T_CASE(test_idle),
	T_CASE(test_int_level),
	T_CASE(test_fault_nack),
	T_CASE(test_fault_mute),
	T_CASE(test_fault_sda_stuck),
	T_CASE(test_fault_int_stuck),
	T_CASE(test_fault_int_storm),
	T_CASE(test_fault_bad_count),
	T_CASE(test_fault_int_open),
	T_CASE(test_set_product),
	T_CASE(test_register_access),
};

int
main(void)
{
	return (t_main(cases, T_NCASES(cases)));
}
