/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Simulated GT911. Every rule here comes from the GT911 Programming Guide
 * (PG), cited by section; see gt911_sim.h for what the model covers.
 */

#include <errno.h>
#include <string.h>

#include "gt911_sim.h"

/*
 * Register addresses (PG 3). The simulator keeps its own list instead of
 * using the driver's, so that a wrong address in the driver fails a test.
 */
#define R_COMMAND	0x8040
#define R_ESD_CHECK	0x8041
#define R_COMMAND_CHECK 0x8046
#define R_CFG		0x8047 /* Config_Version, first configuration byte */
#define R_X_MAX		0x8048
#define R_Y_MAX		0x804a
#define R_TOUCH_NUM	0x804c
#define R_SW1		0x804d /* Module_Switch1 */
#define R_CHKSUM	0x80ff
#define R_FRESH		0x8100
#define R_PRODUCT	0x8140
#define R_FW		0x8144
#define R_X_RES		0x8146
#define R_Y_RES		0x8148
#define R_STATUS	0x814e
#define R_POINT		0x814f

#define TOUCH_NUM_MASK	0x0f
#define SW1_INT_MASK	0x03 /* 0 rising, 1 falling, 2 low, 3 high */
#define ST_READY	0x80
#define POINT_LEN	8
#define MAX_POINTS	5
#define BAD_COUNT	7 /* more points than the chip can report */

/* Touch size of a new finger, until sim_finger_size() changes it. */
#define DEFAULT_SIZE 32

static uint8_t *
reg(struct gt911_sim *s, uint16_t a)
{
	return (&s->reg[a - SIM_REG_BASE]);
}

static bool
in_window(uint16_t a)
{
	return (a >= SIM_REG_BASE && a < SIM_REG_BASE + SIM_REG_SPAN);
}

static void
put_le16(uint8_t *p, uint16_t v)
{
	p[0] = v & 0xff;
	p[1] = v >> 8;
}

/*
 * The configuration checksum (PG 3.2 names the bytes it covers): the
 * value that makes the configuration bytes and the checksum add up to 0
 * modulo 256.
 */
static uint8_t
checksum(const uint8_t *cfg)
{
	unsigned int sum;
	size_t i;

	sum = 0;
	for (i = 0; i < SIM_CFG_LEN; i++)
		sum += cfg[i];
	return ((uint8_t)(0u - sum));
}

static void
violation(struct gt911_sim *s, const char *what)
{
	s->cnt.timing_violations++;
	s->violation = what;
}

static unsigned int
down_count(const struct gt911_sim *s)
{
	unsigned int i, n;

	n = 0;
	for (i = 0; i < SIM_MAX_FINGERS; i++)
		if (s->finger[i].down)
			n++;
	return (n);
}

/*
 * The resolution in the identification block follows X/Y Output Max of
 * the configuration in use. Not in the PG: it lists both but does not
 * link them.
 */
static void
update_id(struct gt911_sim *s)
{
	memcpy(reg(s, R_X_RES), s->flash + (R_X_MAX - R_CFG), 2);
	memcpy(reg(s, R_Y_RES), s->flash + (R_Y_MAX - R_CFG), 2);
}

/*
 * What the chip does when it initialises, after a reset or by itself
 * after ESD: configuration from flash, ESD_Check 0 (PG 3.1), no report
 * pending. A finger still on the glass is reported again.
 */
static void
chip_init(struct gt911_sim *s)
{
	memset(s->reg, 0, sizeof(s->reg));
	memcpy(reg(s, R_CFG), s->flash, SIM_CFG_LEN + 1);
	memcpy(reg(s, R_PRODUCT), s->product, sizeof(s->product));
	put_le16(reg(s, R_FW), s->fw_version);
	update_id(s);
	s->int_asserted = false;
	s->changed = down_count(s) > 0;
}

/*
 * Starts in reset, with INT not driven: on the target board the RESET
 * line has a pull-down until the host drives it. The configuration in
 * flash is 800x480, 5 points, falling-edge INT, version 'A'.
 */
void
sim_init(struct gt911_sim *s)
{
	memset(s, 0, sizeof(*s));
	s->rst_asserted = true;
	s->int_drive = SIM_PIN_INPUT;
	s->addr = SIM_ADDR_LOW;
	s->boot_us = SIM_BOOT_US;
	memcpy(s->product, "911", 4);
	s->fw_version = 0x1060;

	s->flash[R_CFG - R_CFG] = 'A';
	put_le16(s->flash + (R_X_MAX - R_CFG), 800);
	put_le16(s->flash + (R_Y_MAX - R_CFG), 480);
	s->flash[R_TOUCH_NUM - R_CFG] = MAX_POINTS;
	s->flash[R_SW1 - R_CFG] = 1;
	s->flash[SIM_CFG_LEN] = checksum(s->flash);
}

void
sim_delay_us(struct gt911_sim *s, uint32_t us)
{
	s->now_us += us;
}

/* True once the chip is out of reset and has had time to start. */
bool
sim_running(const struct gt911_sim *s)
{
	return (!s->rst_asserted && s->released &&
	    s->now_us - s->release_us >= s->boot_us);
}

/*
 * RESET, active low; assert is true for low. Asserting it stops the chip
 * and frees a stuck SDA. Releasing it latches the I2C address from the
 * INT level (PG 4.2) and starts the chip.
 */
void
sim_rst_pin(struct gt911_sim *s, bool assert)
{
	if (assert == s->rst_asserted)
		return;
	if (assert) {
		s->rst_asserted = true;
		s->rst_changed_us = s->now_us;
		s->selecting = false;
		s->sda_stuck = false;
		s->int_asserted = false;
		s->cnt.resets++;
		return;
	}

	if (s->now_us - s->rst_changed_us < SIM_T_RST_LOW_US)
		violation(s, "RESET low for too short a time (PG 4.1)");
	if (s->int_open || s->int_drive == SIM_PIN_INPUT) {
		/*
		 * Not in the PG: the address a floating INT selects. The
		 * model takes 0x5d and counts it.
		 */
		s->cnt.addr_undefined++;
		s->addr = SIM_ADDR_LOW;
	} else {
		if (s->now_us - s->int_changed_us < SIM_T_INT_SETUP_US)
			violation(s,
			    "INT set too late before RESET release (PG 4.2)");
		s->addr = s->int_drive == SIM_PIN_HIGH ? SIM_ADDR_HIGH :
							 SIM_ADDR_LOW;
	}
	s->rst_asserted = false;
	s->rst_changed_us = s->now_us;
	s->released = true;
	s->release_us = s->now_us;
	s->selecting = true;
	chip_init(s);
}

/*
 * INT as the host drives it. During the address selection after a reset
 * the host must hold the address level for a while after the release,
 * then drive INT low for a while before it makes INT an input (PG 4.2).
 */
void
sim_int_pin(struct gt911_sim *s, enum sim_pin p)
{
	uint64_t start;

	if (p == s->int_drive)
		return;
	if (s->selecting) {
		if (s->now_us - s->release_us < SIM_T_INT_HOLD_US)
			violation(s,
			    "INT changed too soon after RESET release (PG 4.2)");
		if (p == SIM_PIN_INPUT) {
			start = s->int_low_us;
			if (start < s->release_us + SIM_T_INT_HOLD_US)
				start = s->release_us + SIM_T_INT_HOLD_US;
			if (s->int_drive != SIM_PIN_LOW)
				violation(s,
				    "INT not driven low before input (PG 4.2)");
			else if (s->now_us < start + SIM_T_INT_LOW_US)
				violation(s,
				    "INT low for too short a time (PG 4.2)");
			s->selecting = false;
			s->int_input_us = s->now_us;
		}
	}
	if (p == SIM_PIN_LOW)
		s->int_low_us = s->now_us;
	s->int_changed_us = s->now_us;
	s->int_drive = p;
}

static bool
active_high(const struct gt911_sim *s)
{
	uint8_t mode;

	mode = s->reg[R_SW1 - SIM_REG_BASE] & SW1_INT_MASK;
	return (mode == 0 || mode == 3);
}

/*
 * The INT level the host reads. In edge modes INT rests at its idle level
 * and moves to the active level for a new report (PG 5); the same idea is
 * used for the level modes. Not in the PG: the level of an undriven line
 * with no chip on it; the model reads low.
 */
bool
sim_int_level(const struct gt911_sim *s)
{
	if (s->int_drive != SIM_PIN_INPUT)
		return (s->int_drive == SIM_PIN_HIGH);
	if (s->int_open || s->mute || !sim_running(s))
		return (false);
	return (active_high(s) ? s->int_asserted : !s->int_asserted);
}

/*
 * Config_Fresh was set to 1: take the configuration in the registers if
 * its checksum is right and its version allows it (PG 3.2, 4.4). Either
 * way the registers then show the configuration in use. Not in the PG:
 * that Config_Fresh reads 0 afterwards, and what the registers read after
 * a refused configuration.
 */
static void
take_config(struct gt911_sim *s)
{
	uint8_t *cfg;
	bool take;

	cfg = reg(s, R_CFG);
	if (checksum(cfg) != cfg[SIM_CFG_LEN]) {
		take = false;
	} else if (cfg[0] == 0) {
		/* Version 0 resets the version to 'A' (PG 3.2). */
		cfg[0] = 'A';
		cfg[SIM_CFG_LEN] = checksum(cfg);
		take = true;
	} else if (cfg[0] != s->flash[0]) {
		/* Only a later version is taken (PG 3.2). */
		take = cfg[0] > s->flash[0];
	} else {
		/* The same version is taken only with changed contents. */
		take = memcmp(cfg, s->flash, SIM_CFG_LEN + 1) != 0;
	}

	if (take) {
		memcpy(s->flash, cfg, SIM_CFG_LEN + 1);
		update_id(s);
		s->cnt.cfg_writes++;
	} else {
		memcpy(cfg, s->flash, SIM_CFG_LEN + 1);
		s->cnt.cfg_ignored++;
	}
	*reg(s, R_FRESH) = 0;
}

static void
reg_write(struct gt911_sim *s, uint16_t a, uint8_t v)
{
	if (a == R_STATUS) {
		/* The host clears the status once it has read the report. */
		if ((*reg(s, a) & ST_READY) != 0 && v == 0)
			s->cnt.status_clears++;
		*reg(s, a) = v;
	} else if (a == R_FRESH) {
		*reg(s, a) = v;
		if (v == 1)
			take_config(s);
	} else if (a == R_COMMAND || a == R_ESD_CHECK || a == R_COMMAND_CHECK ||
	    (a >= R_CFG && a <= R_CHKSUM)) {
		*reg(s, a) = v;
	}
	/* Other registers are read-only or not modelled: the byte is lost. */
}

static uint8_t
reg_read(struct gt911_sim *s, uint16_t a)
{
	if (!in_window(a))
		return (0);
	return (*reg(s, a));
}

/*
 * A configuration may be sent only once INT has been an input for a while
 * after a reset (PG 4.3).
 */
static void
check_cfg_time(struct gt911_sim *s)
{
	if (s->selecting || s->now_us - s->int_input_us < SIM_T_CFG_WAIT_US)
		violation(s, "configuration sent too early (PG 4.3)");
}

/*
 * One I2C transfer to the 7-bit address addr: wlen bytes written, then
 * rlen bytes read after a repeated start. The first two bytes written set
 * the register address, high byte first; later bytes are written from
 * there on, and the read goes on from where the write stopped, the
 * address moving up by one per byte (PG 2.1, 2.2). A read with nothing
 * written goes on from the last address. Returns 0, EIO when the chip does
 * not acknowledge, or EINVAL for a single written byte, which cannot set
 * a register address.
 */
int
sim_xfer(struct gt911_sim *s, uint8_t addr, const uint8_t *w, size_t wlen,
    uint8_t *r, size_t rlen)
{
	bool cfg_checked;
	size_t i;

	s->cnt.xfers++;
	if (s->mute || s->sda_stuck || !sim_running(s) || addr != s->addr)
		goto nack;
	if (s->nack_next > 0) {
		s->nack_next--;
		goto nack;
	}
	if (wlen == 1) {
		s->cnt.bad_xfers++;
		return (EINVAL);
	}

	cfg_checked = false;
	if (wlen >= 2) {
		s->ptr = (uint16_t)(w[0] << 8 | w[1]);
		for (i = 2; i < wlen; i++) {
			if (!cfg_checked && s->ptr >= R_CFG &&
			    s->ptr <= R_FRESH) {
				check_cfg_time(s);
				cfg_checked = true;
			}
			reg_write(s, s->ptr++, w[i]);
		}
	}
	for (i = 0; i < rlen; i++)
		r[i] = reg_read(s, s->ptr++);
	return (0);

nack:
	s->cnt.nacks++;
	return (EIO);
}

static struct sim_finger *
find_finger(struct gt911_sim *s, uint8_t id)
{
	size_t i;

	for (i = 0; i < SIM_MAX_FINGERS; i++)
		if (s->finger[i].down && s->finger[i].id == id)
			return (&s->finger[i]);
	return (NULL);
}

/*
 * Puts a finger with track ID id on the glass. Returns EEXIST if that ID
 * is already down, ENOSPC if SIM_MAX_FINGERS are.
 */
int
sim_finger_down(struct gt911_sim *s, uint8_t id, uint16_t x, uint16_t y)
{
	struct sim_finger *f;
	size_t i;

	if (find_finger(s, id) != NULL)
		return (EEXIST);
	for (i = 0; i < SIM_MAX_FINGERS; i++)
		if (!s->finger[i].down)
			break;
	if (i == SIM_MAX_FINGERS)
		return (ENOSPC);
	f = &s->finger[i];
	f->down = true;
	f->id = id;
	f->x = x;
	f->y = y;
	f->size = DEFAULT_SIZE;
	s->changed = true;
	return (0);
}

int
sim_finger_move(struct gt911_sim *s, uint8_t id, uint16_t x, uint16_t y)
{
	struct sim_finger *f;

	if ((f = find_finger(s, id)) == NULL)
		return (ENOENT);
	f->x = x;
	f->y = y;
	s->changed = true;
	return (0);
}

int
sim_finger_size(struct gt911_sim *s, uint8_t id, uint16_t size)
{
	struct sim_finger *f;

	if ((f = find_finger(s, id)) == NULL)
		return (ENOENT);
	f->size = size;
	s->changed = true;
	return (0);
}

int
sim_finger_up(struct gt911_sim *s, uint8_t id)
{
	struct sim_finger *f;

	if ((f = find_finger(s, id)) == NULL)
		return (ENOENT);
	f->down = false;
	s->changed = true;
	return (0);
}

/* INT moves to its active level for the host (PG 5, step 2). */
static void
int_pulse(struct gt911_sim *s)
{
	if (s->int_stuck || s->int_open)
		return;
	s->int_asserted = true;
	s->cnt.int_edges++;
}

/*
 * One scan period. A report the host has not cleared yet is announced
 * again with a new INT pulse and keeps its old coordinates, however the
 * fingers moved (PG 5, steps 3 to 5). Otherwise a new report is loaded:
 * the status byte with the ready bit and the number of points, then each
 * point (PG 3.3), at most Touch_Number of them (PG 3.2).
 *
 * Not in the PG: the model reports in every period while a finger is
 * down, and once more with 0 points after the last finger lifts; points
 * are in the order the fingers went down.
 */
void
sim_scan(struct gt911_sim *s)
{
	struct sim_finger *f;
	uint8_t *p, *st;
	unsigned int i, max, n;

	if (!sim_running(s) || s->mute)
		return;
	s->cnt.scans++;
	st = reg(s, R_STATUS);
	if ((*st & ST_READY) != 0) {
		s->cnt.repulses++;
		int_pulse(s);
		return;
	}
	if (!s->changed && down_count(s) == 0) {
		/* Nothing new: INT back at its idle level (PG 5, step 1). */
		s->int_asserted = false;
		return;
	}

	max = *reg(s, R_TOUCH_NUM) & TOUCH_NUM_MASK;
	if (max > MAX_POINTS)
		max = MAX_POINTS;
	p = reg(s, R_POINT);
	memset(p, 0, MAX_POINTS * POINT_LEN);
	n = 0;
	for (i = 0; i < SIM_MAX_FINGERS && n < max; i++) {
		f = &s->finger[i];
		if (!f->down)
			continue;
		p[0] = f->id;
		put_le16(p + 1, f->x);
		put_le16(p + 3, f->y);
		put_le16(p + 5, f->size);
		p += POINT_LEN;
		n++;
	}
	*st = (uint8_t)(ST_READY | (s->bad_count ? BAD_COUNT : n));
	s->bad_count = false;
	s->changed = false;
	s->cnt.reports++;
	int_pulse(s);
}

/* Sets the product ID, up to 4 characters ("911", "9110"). */
void
sim_set_product(struct gt911_sim *s, const char *id)
{
	size_t i;

	memset(s->product, 0, sizeof(s->product));
	for (i = 0; i < sizeof(s->product) && id[i] != '\0'; i++)
		s->product[i] = (uint8_t)id[i];
	if (sim_running(s))
		memcpy(reg(s, R_PRODUCT), s->product, sizeof(s->product));
}

/*
 * Replaces the configuration in flash with the SIM_CFG_LEN bytes and the
 * checksum at cfg, as they are, so a test can give the chip a bad
 * checksum. A running chip shows it at once.
 */
void
sim_set_config(struct gt911_sim *s, const uint8_t *cfg)
{
	memcpy(s->flash, cfg, SIM_CFG_LEN + 1);
	if (sim_running(s)) {
		memcpy(reg(s, R_CFG), s->flash, SIM_CFG_LEN + 1);
		update_id(s);
	}
}

/* The next n transfers are not acknowledged. */
void
sim_fault_nack(struct gt911_sim *s, uint32_t n)
{
	s->nack_next = n;
}

/* The panel is unplugged: no I2C answer, no scans, no INT. */
void
sim_fault_mute(struct gt911_sim *s, bool on)
{
	s->mute = on;
}

/*
 * The chip re-initialises by itself, as after an electrostatic discharge:
 * ESD_Check reads 0 again (PG 3.1) and the configuration comes back from
 * flash. The address stays.
 */
void
sim_fault_esd(struct gt911_sim *s)
{
	if (sim_running(s))
		chip_init(s);
}

/* SDA is held low: no transfer gets through until RESET is asserted. */
void
sim_fault_sda_stuck(struct gt911_sim *s)
{
	s->sda_stuck = true;
}

/* INT never moves: reports are loaded but the host gets no pulse. */
void
sim_fault_int_stuck(struct gt911_sim *s, bool on)
{
	s->int_stuck = on;
}

/*
 * The INT wire is broken: the chip does not see the host's level at reset
 * and the host does not see the chip's pulses.
 */
void
sim_fault_int_open(struct gt911_sim *s, bool on)
{
	s->int_open = on;
}

/* n INT pulses with no report behind them. */
void
sim_fault_int_storm(struct gt911_sim *s, uint32_t n)
{
	if (!sim_running(s) || s->mute)
		return;
	while (n-- > 0)
		int_pulse(s);
}

/* The next report counts more points than the chip can have. */
void
sim_fault_bad_count(struct gt911_sim *s)
{
	s->bad_count = true;
}
