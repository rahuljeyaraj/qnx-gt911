/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Tests for the GT911 protocol layer (gt911.c) against the simulated
 * chip: the reset sequence must meet every minimum time the simulator
 * checks, and each rule of the GT911 Programming Guide the driver relies
 * on is exercised. Expected configuration bytes and checksums were worked
 * out by hand from the guide.
 */

#include <errno.h>
#include <string.h>

#include "gt911.h"
#include "gt911_sim.h"
#include "t.h"

static struct gt911_sim sim;
static struct gt911 dev;
static struct gt911_info info;

/* Test controls for the adapter: fail the n-th transfer or a pin. */
static uint32_t fail_xfer_in;
static int pin_error;

static int
b_xfer(void *arg, uint8_t addr, const uint8_t *w, size_t wlen, uint8_t *r,
    size_t rlen)
{
	if (fail_xfer_in > 0 && --fail_xfer_in == 0)
		return (EIO);
	return (sim_xfer(arg, addr, w, wlen, r, rlen));
}

static int
b_int_pin(void *arg, enum gt911_pin p)
{
	if (pin_error != 0)
		return (pin_error);
	switch (p) {
	case GT911_PIN_LOW:
		sim_int_pin(arg, SIM_PIN_LOW);
		break;
	case GT911_PIN_HIGH:
		sim_int_pin(arg, SIM_PIN_HIGH);
		break;
	case GT911_PIN_INPUT:
		sim_int_pin(arg, SIM_PIN_INPUT);
		break;
	}
	return (0);
}

static int
b_rst_pin(void *arg, bool assert)
{
	if (pin_error != 0)
		return (pin_error);
	sim_rst_pin(arg, assert);
	return (0);
}

static void
b_delay_us(void *arg, uint32_t us)
{
	sim_delay_us(arg, us);
}

static const struct gt911_bus_ops ops = {
	.xfer = b_xfer,
	.int_pin = b_int_pin,
	.rst_pin = b_rst_pin,
	.delay_us = b_delay_us,
};

static struct gt911_cfg
cfg_default(void)
{
	struct gt911_cfg cfg = {
		.addr = GT911_ADDR_LOW,
		.cfg_write = false,
		.x_max = 0,
		.y_max = 0,
		.touch_num = 0,
		.int_mode = GT911_INT_MODE_KEEP,
	};

	return (cfg);
}

static void
new_chip(void)
{
	sim_init(&sim);
	fail_xfer_in = 0;
	pin_error = 0;
}

/* Init, reset and probe the current simulated chip. */
static int
start(const struct gt911_cfg *cfg)
{
	int error;

	if ((error = gt911_init(&dev, &ops, &sim, cfg)) != 0)
		return (error);
	if ((error = gt911_reset(&dev)) != 0)
		return (error);
	return (gt911_probe(&dev, &info));
}

static int
start_default(void)
{
	struct gt911_cfg cfg = cfg_default();

	new_chip();
	return (start(&cfg));
}

static void
expect_no_violation(void)
{
	if (!T_EQ_U32(sim.cnt.timing_violations, 0))
		t_diag("%s", sim.violation);
	T_EQ_U32(sim.cnt.addr_undefined, 0);
}

static void
expect_chip_cfg(const uint8_t *first7, uint8_t chksum)
{
	uint8_t w[2] = { 0x80, 0x47 }, buf[GT911_CFG_LEN + 1];

	if (!T_EQ_U32(sim_xfer(&sim, sim.addr, w, 2, buf, sizeof(buf)), 0))
		return;
	T_EQ_BYTES(buf, first7, 7);
	T_EQ_U32(buf[GT911_CFG_LEN], chksum);
}

static void
cfg_block(uint8_t *cfg, const uint8_t *first7, uint8_t chksum)
{
	memset(cfg, 0, GT911_CFG_LEN + 1);
	memcpy(cfg, first7, 7);
	cfg[GT911_CFG_LEN] = chksum;
}

static const uint8_t cfg_800[7] = { 0x41, 0x20, 0x03, 0xe0, 0x01, 0x05, 0x01 };

static void
test_init_rejects(void)
{
	struct gt911_cfg cfg;

	cfg = cfg_default();
	cfg.addr = 0x20;
	T_EQ_U32(gt911_init(&dev, &ops, &sim, &cfg), EINVAL);
	cfg = cfg_default();
	cfg.touch_num = 6;
	T_EQ_U32(gt911_init(&dev, &ops, &sim, &cfg), EINVAL);
	cfg = cfg_default();
	cfg.int_mode = 4;
	T_EQ_U32(gt911_init(&dev, &ops, &sim, &cfg), EINVAL);
	cfg.int_mode = -2;
	T_EQ_U32(gt911_init(&dev, &ops, &sim, &cfg), EINVAL);
	cfg.int_mode = GT911_SW1_INT_HIGH;
	T_EQ_U32(gt911_init(&dev, &ops, &sim, &cfg), 0);
}

static void
test_start_low(void)
{
	struct gt911_counters cnt;

	T_EQ_U32(start_default(), 0);
	expect_no_violation();
	T_EQ_U32(sim.addr, GT911_ADDR_LOW);
	T_ASSERT(strcmp(info.product, "911") == 0);
	T_EQ_U32(info.addr, GT911_ADDR_LOW);
	T_EQ_U32(info.fw_version, 0x1060);
	T_EQ_U32(info.vendor_id, 0);
	T_EQ_U32(info.cfg_version, 'A');
	T_EQ_U32(info.x_max, 800);
	T_EQ_U32(info.y_max, 480);
	T_EQ_U32(info.touch_num, 5);
	T_EQ_U32(info.int_mode, GT911_SW1_INT_FALLING);
	T_ASSERT(info.cfg_ok);
	T_ASSERT(!info.cfg_written);
	gt911_get_counters(&dev, &cnt);
	T_EQ_U32(cnt.xfer_errors, 0);
	T_EQ_U32(sim.cnt.resets, 0);
}

static void
test_start_high(void)
{
	struct gt911_cfg cfg = cfg_default();

	new_chip();
	cfg.addr = GT911_ADDR_HIGH;
	T_EQ_U32(start(&cfg), 0);
	expect_no_violation();
	T_EQ_U32(sim.addr, GT911_ADDR_HIGH);
	T_EQ_U32(info.addr, GT911_ADDR_HIGH);
	T_EQ_U32(dev.cnt.xfer_errors, 0);
}

/* A reset of a running chip meets the same minimums. */
static void
test_restart(void)
{
	T_EQ_U32(start_default(), 0);
	T_EQ_U32(gt911_reset(&dev), 0);
	T_EQ_U32(gt911_probe(&dev, &info), 0);
	T_EQ_U32(sim.cnt.resets, 1);
	expect_no_violation();
}

static void
test_probe_other_chip(void)
{
	struct gt911_cfg cfg = cfg_default();

	new_chip();
	sim_set_product(&sim, "9110");
	T_EQ_U32(start(&cfg), ENODEV);
	T_ASSERT(strcmp(info.product, "9110") == 0);
}

static void
test_probe_no_answer(void)
{
	struct gt911_cfg cfg = cfg_default();

	new_chip();
	sim_fault_mute(&sim, true);
	T_EQ_U32(start(&cfg), EIO);
	T_EQ_U32(dev.addr, GT911_ADDR_LOW);
	T_EQ_U32(dev.cnt.xfer_errors, 2);
}

/*
 * The INT wire does not reach the chip, which then picks 0x5d: a driver
 * set up for 0x14 finds it at the other address.
 */
static void
test_probe_other_address(void)
{
	struct gt911_cfg cfg = cfg_default();
	struct gt911_report rep;

	new_chip();
	sim_fault_int_open(&sim, true);
	cfg.addr = GT911_ADDR_HIGH;
	T_EQ_U32(start(&cfg), 0);
	T_EQ_U32(info.addr, GT911_ADDR_LOW);
	sim_finger_down(&sim, 0, 1, 2);
	sim_scan(&sim);
	T_EQ_U32(gt911_read_report(&dev, &rep), 0);
	T_EQ_U32(rep.n, 1);
}

static void
test_probe_bad_config(void)
{
	static const struct {
		uint8_t first7[7];
		uint8_t chksum;
	} c[] = {
		/* wrong checksum */
		{ { 0x41, 0x20, 0x03, 0xe0, 0x01, 0x05, 0x01 }, 0xb6 },
		/* version 0 */
		{ { 0x00, 0x20, 0x03, 0xe0, 0x01, 0x05, 0x01 }, 0xf6 },
		/* touch number 0 */
		{ { 0x41, 0x20, 0x03, 0xe0, 0x01, 0x00, 0x01 }, 0xba },
	};
	struct gt911_cfg cfg = cfg_default();
	uint8_t blk[GT911_CFG_LEN + 1];
	size_t i;

	cfg.cfg_write = true;
	cfg.x_max = 1024;
	for (i = 0; i < T_NCASES(c); i++) {
		new_chip();
		cfg_block(blk, c[i].first7, c[i].chksum);
		sim_set_config(&sim, blk);
		if (!T_EQ_U32(start(&cfg), EBADMSG))
			t_diag("case %zu", i);
		T_ASSERT(!info.cfg_ok);
		T_EQ_U32(info.x_max, 800);
		T_EQ_U32(info.y_max, 480);
		/* An untrusted configuration is not written over. */
		T_EQ_U32(gt911_configure(&dev, &info), EBADMSG);
		T_EQ_U32(sim.cnt.cfg_writes, 0);
		T_EQ_U32(sim.cnt.cfg_ignored, 0);
	}
}

/* Reports still work on a chip whose configuration is not valid. */
static void
test_bad_config_reports(void)
{
	struct gt911_cfg cfg = cfg_default();
	struct gt911_report rep;
	uint8_t blk[GT911_CFG_LEN + 1];

	new_chip();
	cfg_block(blk, cfg_800, 0xb6);
	sim_set_config(&sim, blk);
	T_EQ_U32(start(&cfg), EBADMSG);
	sim_finger_down(&sim, 0, 1, 2);
	sim_scan(&sim);
	T_EQ_U32(gt911_read_report(&dev, &rep), 0);
	T_EQ_U32(rep.n, 1);
}

/* Without cfg_write nothing is ever written to the configuration. */
static void
test_no_write_without_cfg_write(void)
{
	struct gt911_cfg cfg = cfg_default();

	new_chip();
	cfg.x_max = 1024;
	cfg.y_max = 600;
	cfg.touch_num = 2;
	cfg.int_mode = GT911_SW1_INT_RISING;
	T_EQ_U32(start(&cfg), 0);
	T_EQ_U32(gt911_configure(&dev, &info), 0);
	T_ASSERT(!info.cfg_written);
	T_EQ_U32(dev.cnt.cfg_writes, 0);
	T_EQ_U32(sim.cnt.cfg_writes, 0);
	T_EQ_U32(sim.cnt.cfg_ignored, 0);
	T_EQ_U32(info.x_max, 800);
	expect_chip_cfg(cfg_800, 0xb5);
}

static void
test_write_equal_fields(void)
{
	struct gt911_cfg cfg = cfg_default();

	new_chip();
	cfg.cfg_write = true;
	cfg.x_max = 800;
	cfg.y_max = 480;
	cfg.touch_num = 5;
	cfg.int_mode = GT911_SW1_INT_FALLING;
	T_EQ_U32(start(&cfg), 0);
	T_EQ_U32(gt911_configure(&dev, &info), 0);
	T_ASSERT(!info.cfg_written);
	T_EQ_U32(dev.cnt.cfg_writes, 0);
	T_EQ_U32(sim.cnt.cfg_writes + sim.cnt.cfg_ignored, 0);
}

static void
test_write_x_max(void)
{
	static const uint8_t want[7] = { 0x41, 0x00, 0x04, 0xe0, 0x01, 0x05,
		0x01 };
	struct gt911_cfg cfg = cfg_default();

	new_chip();
	cfg.cfg_write = true;
	cfg.x_max = 1024;
	T_EQ_U32(start(&cfg), 0);
	T_EQ_U32(gt911_configure(&dev, &info), 0);
	T_ASSERT(info.cfg_written);
	T_EQ_U32(info.x_max, 1024);
	T_EQ_U32(dev.cnt.cfg_writes, 1);
	T_EQ_U32(sim.cnt.cfg_writes, 1);
	expect_no_violation();
	expect_chip_cfg(want, 0xd4);

	/* The chip keeps it across a reset; nothing to write the next time. */
	T_EQ_U32(gt911_reset(&dev), 0);
	T_EQ_U32(gt911_probe(&dev, &info), 0);
	T_EQ_U32(info.x_max, 1024);
	T_EQ_U32(gt911_configure(&dev, &info), 0);
	T_ASSERT(!info.cfg_written);
	T_EQ_U32(sim.cnt.cfg_writes, 1);
}

static void
test_write_touch_num_int_mode(void)
{
	static const uint8_t want[7] = { 0x41, 0x20, 0x03, 0xe0, 0x01, 0x02,
		0x00 };
	struct gt911_cfg cfg = cfg_default();
	struct gt911_report rep;

	new_chip();
	cfg.cfg_write = true;
	cfg.touch_num = 2;
	cfg.int_mode = GT911_SW1_INT_RISING;
	T_EQ_U32(start(&cfg), 0);
	T_EQ_U32(gt911_configure(&dev, &info), 0);
	T_EQ_U32(info.touch_num, 2);
	T_EQ_U32(info.int_mode, GT911_SW1_INT_RISING);
	expect_chip_cfg(want, 0xb9);

	sim_finger_down(&sim, 0, 1, 1);
	sim_finger_down(&sim, 1, 2, 2);
	sim_finger_down(&sim, 2, 3, 3);
	sim_scan(&sim);
	T_EQ_U32(gt911_read_report(&dev, &rep), 0);
	T_EQ_U32(rep.n, 2);
}

/* A configuration the chip does not keep is reported. */
static void
test_write_not_kept(void)
{
	static const uint8_t cfg_b[7] = { 0x42, 0x20, 0x03, 0xe0, 0x01, 0x05,
		0x01 };
	struct gt911_cfg cfg = cfg_default();
	uint8_t blk[GT911_CFG_LEN + 1];

	/* The chip's version went up after the probe: it refuses ours. */
	new_chip();
	cfg.cfg_write = true;
	cfg.x_max = 1024;
	T_EQ_U32(start(&cfg), 0);
	cfg_block(blk, cfg_b, 0xb4);
	sim_set_config(&sim, blk);
	T_EQ_U32(gt911_configure(&dev, &info), EIO);
	T_ASSERT(!info.cfg_written);
	T_EQ_U32(info.x_max, 800);
	T_EQ_U32(dev.cnt.cfg_writes, 1);
	T_EQ_U32(sim.cnt.cfg_ignored, 1);

	/* The write goes through but the read-back fails. */
	new_chip();
	T_EQ_U32(start(&cfg), 0);
	fail_xfer_in = 2;
	T_EQ_U32(gt911_configure(&dev, &info), EIO);
	T_ASSERT(!info.cfg_written);
	T_EQ_U32(sim.cnt.cfg_writes, 1);
}

static void
test_report(void)
{
	struct gt911_report rep;

	T_EQ_U32(start_default(), 0);
	sim_finger_down(&sim, 3, 400, 240);
	sim_scan(&sim);
	T_EQ_U32(gt911_read_report(&dev, &rep), 0);
	T_ASSERT(rep.ready);
	if (T_EQ_U32(rep.n, 1)) {
		T_EQ_U32(rep.pt[0].id, 3);
		T_EQ_U32(rep.pt[0].x, 400);
		T_EQ_U32(rep.pt[0].y, 240);
		T_EQ_U32(rep.pt[0].size, 32);
	}
	T_EQ_U32(sim.cnt.status_clears, 1);

	/* Nothing new: not ready, and the status is not written. */
	T_EQ_U32(gt911_read_report(&dev, &rep), 0);
	T_ASSERT(!rep.ready);
	T_EQ_U32(dev.cnt.not_ready, 1);
	T_EQ_U32(sim.cnt.status_clears, 1);
}

/*
 * A failed read leaves the status set: the chip pulses INT again with the
 * same report, and the next read gets it.
 */
static void
test_report_read_fails(void)
{
	struct gt911_report rep;

	T_EQ_U32(start_default(), 0);
	sim_finger_down(&sim, 0, 100, 100);
	sim_scan(&sim);
	sim_fault_nack(&sim, 1);
	T_EQ_U32(gt911_read_report(&dev, &rep), EIO);
	T_ASSERT(!rep.ready);
	T_EQ_U32(sim.cnt.status_clears, 0);

	sim_finger_move(&sim, 0, 200, 200);
	sim_scan(&sim);
	T_EQ_U32(sim.cnt.repulses, 1);
	T_EQ_U32(gt911_read_report(&dev, &rep), 0);
	if (T_EQ_U32(rep.n, 1))
		T_EQ_U32(rep.pt[0].x, 100);
	T_EQ_U32(sim.cnt.status_clears, 1);
	T_EQ_U32(dev.cnt.xfer_errors, 1);
}

/* A failed clear still delivers the report; the chip announces it again. */
static void
test_report_clear_fails(void)
{
	struct gt911_report rep;

	T_EQ_U32(start_default(), 0);
	sim_finger_down(&sim, 0, 100, 100);
	sim_scan(&sim);
	fail_xfer_in = 2;
	T_EQ_U32(gt911_read_report(&dev, &rep), 0);
	T_EQ_U32(rep.n, 1);
	T_EQ_U32(dev.cnt.xfer_errors, 1);
	sim_scan(&sim);
	T_EQ_U32(sim.cnt.repulses, 1);
	T_EQ_U32(gt911_read_report(&dev, &rep), 0);
	T_EQ_U32(rep.n, 1);
	T_EQ_U32(sim.cnt.status_clears, 1);
}

static void
test_report_bad_count(void)
{
	struct gt911_report rep;

	T_EQ_U32(start_default(), 0);
	sim_fault_bad_count(&sim);
	sim_finger_down(&sim, 0, 1, 1);
	sim_scan(&sim);
	T_EQ_U32(gt911_read_report(&dev, &rep), EBADMSG);
	T_EQ_U32(rep.n, 0);
	T_EQ_U32(dev.cnt.bad_frames, 1);
	T_EQ_U32(sim.cnt.status_clears, 1);
	sim_scan(&sim);
	T_EQ_U32(gt911_read_report(&dev, &rep), 0);
	T_EQ_U32(rep.n, 1);
}

static void
test_report_release(void)
{
	struct gt911_report rep;

	T_EQ_U32(start_default(), 0);
	sim_finger_down(&sim, 0, 1, 1);
	sim_scan(&sim);
	T_EQ_U32(gt911_read_report(&dev, &rep), 0);
	sim_finger_up(&sim, 0);
	sim_scan(&sim);
	T_EQ_U32(gt911_read_report(&dev, &rep), 0);
	T_ASSERT(rep.ready);
	T_EQ_U32(rep.n, 0);
}

static void
test_esd(void)
{
	bool seen;

	T_EQ_U32(start_default(), 0);
	T_EQ_U32(gt911_esd_arm(&dev), 0);
	T_EQ_U32(gt911_esd_check(&dev, &seen), 0);
	T_ASSERT(!seen);
	sim_fault_esd(&sim);
	T_EQ_U32(gt911_esd_check(&dev, &seen), 0);
	T_ASSERT(seen);
	T_EQ_U32(dev.cnt.esd_resets, 1);

	T_EQ_U32(gt911_esd_arm(&dev), 0);
	sim_fault_nack(&sim, 1);
	seen = true;
	T_EQ_U32(gt911_esd_check(&dev, &seen), EIO);
	T_ASSERT(!seen);
}

static void
test_pin_error(void)
{
	struct gt911_cfg cfg = cfg_default();

	new_chip();
	T_EQ_U32(gt911_init(&dev, &ops, &sim, &cfg), 0);
	pin_error = EPERM;
	T_EQ_U32(gt911_reset(&dev), EPERM);
}

static const struct t_case cases[] = {
	T_CASE(test_init_rejects),
	T_CASE(test_start_low),
	T_CASE(test_start_high),
	T_CASE(test_restart),
	T_CASE(test_probe_other_chip),
	T_CASE(test_probe_no_answer),
	T_CASE(test_probe_other_address),
	T_CASE(test_probe_bad_config),
	T_CASE(test_bad_config_reports),
	T_CASE(test_no_write_without_cfg_write),
	T_CASE(test_write_equal_fields),
	T_CASE(test_write_x_max),
	T_CASE(test_write_touch_num_int_mode),
	T_CASE(test_write_not_kept),
	T_CASE(test_report),
	T_CASE(test_report_read_fails),
	T_CASE(test_report_clear_fails),
	T_CASE(test_report_bad_count),
	T_CASE(test_report_release),
	T_CASE(test_esd),
	T_CASE(test_pin_error),
};

int
main(void)
{
	return (t_main(cases, T_NCASES(cases)));
}
