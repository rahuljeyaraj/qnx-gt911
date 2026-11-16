/*
 * SPDX-FileCopyrightText: 2020, 2025 NXP
 * SPDX-FileCopyrightText: 2020 Mark Olsson <mark@markolsson.se>
 * SPDX-FileCopyrightText: 2020 Teslabs Engineering S.L.
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from Zephyr drivers/input/input_gt911.c (commit c4647e2491ff).
 * Changed for QNX mtouch; see git history for details.
 */

/*
 * GT911 protocol layer. References are to the GT911 Programming Guide
 * (PG). The chip is reached only through struct gt911_bus_ops; every
 * function runs on the caller's thread (the plug-in's event thread, or
 * mtouch's thread during init) and returns 0 or a positive errno value.
 */

#include <errno.h>
#include <string.h>

#include "gt911.h"

/*
 * Waits of the reset and address-select sequence (PG 4.1 to 4.3), each a
 * minimum from the guide with margin.
 */
#define RST_LOW_US  1000  /* RESET low and INT at the address level */
#define INT_HOLD_US 10000 /* INT kept at the address level after release */
#define INT_LOW_US  50000 /* INT low before it becomes an input */
#define CFG_WAIT_US 50000 /* INT an input before the first access */

static uint16_t
get_le16(const uint8_t *p)
{
	return ((uint16_t)(p[0] | p[1] << 8));
}

static void
put_le16(uint8_t *p, uint16_t v)
{
	p[0] = v & 0xff;
	p[1] = v >> 8;
}

static void
put_reg(uint8_t *p, uint16_t reg)
{
	p[0] = reg >> 8;
	p[1] = reg & 0xff;
}

static int
xfer(struct gt911 *dev, const uint8_t *w, size_t wlen, uint8_t *r, size_t rlen)
{
	int error;

	error = dev->ops->xfer(dev->arg, dev->addr, w, wlen, r, rlen);
	if (error != 0)
		dev->cnt.xfer_errors++;
	return (error);
}

/* Reads len registers from reg on (PG 2.2). */
static int
read_regs(struct gt911 *dev, uint16_t reg, uint8_t *buf, size_t len)
{
	uint8_t w[2];

	put_reg(w, reg);
	return (xfer(dev, w, sizeof(w), buf, len));
}

static int
write_reg(struct gt911 *dev, uint16_t reg, uint8_t v)
{
	uint8_t w[3];

	put_reg(w, reg);
	w[2] = v;
	return (xfer(dev, w, sizeof(w), NULL, 0));
}

/* Configuration fields, as offsets into a block read from GT911_CFG_FIRST. */
#define CFG_OFF(reg) ((reg) - GT911_CFG_FIRST)

/*
 * Sets up dev to talk to one chip through ops. Does no I/O. Returns
 * EINVAL if cfg asks for something the chip cannot do.
 */
int
gt911_init(struct gt911 *dev, const struct gt911_bus_ops *ops, void *arg,
    const struct gt911_cfg *cfg)
{
	if (cfg->addr != GT911_ADDR_LOW && cfg->addr != GT911_ADDR_HIGH)
		return (EINVAL);
	if (cfg->touch_num > GT911_MAX_POINTS)
		return (EINVAL);
	if (cfg->int_mode != GT911_INT_MODE_KEEP &&
	    (cfg->int_mode < GT911_SW1_INT_RISING ||
		cfg->int_mode > GT911_SW1_INT_HIGH))
		return (EINVAL);

	memset(dev, 0, sizeof(*dev));
	dev->ops = ops;
	dev->arg = arg;
	dev->cfg = *cfg;
	dev->addr = cfg->addr;
	dev->touch_num = GT911_MAX_POINTS;
	return (0);
}

/*
 * Resets the chip and selects its I2C address with the INT level (PG 4.1,
 * 4.2): RESET low, INT at the address level, RESET released, INT held,
 * then driven low and made an input. Then waits as PG 4.3 asks before a
 * configuration is sent, so the chip is ready for gt911_probe(). Returns
 * the error of a pin operation that failed.
 */
int
gt911_reset(struct gt911 *dev)
{
	const struct gt911_bus_ops *ops;
	enum gt911_pin level;
	int error;

	ops = dev->ops;
	dev->addr = dev->cfg.addr;
	level = dev->addr == GT911_ADDR_HIGH ? GT911_PIN_HIGH : GT911_PIN_LOW;

	/* RESET first: until then the chip may be driving INT itself. */
	if ((error = ops->rst_pin(dev->arg, true)) != 0)
		return (error);
	if ((error = ops->int_pin(dev->arg, level)) != 0)
		return (error);
	ops->delay_us(dev->arg, RST_LOW_US);
	if ((error = ops->rst_pin(dev->arg, false)) != 0)
		return (error);
	ops->delay_us(dev->arg, INT_HOLD_US);
	if ((error = ops->int_pin(dev->arg, GT911_PIN_LOW)) != 0)
		return (error);
	ops->delay_us(dev->arg, INT_LOW_US);
	if ((error = ops->int_pin(dev->arg, GT911_PIN_INPUT)) != 0)
		return (error);
	ops->delay_us(dev->arg, CFG_WAIT_US);
	return (0);
}

static void
info_from_cfg(struct gt911_info *info, const uint8_t *cfg)
{
	info->cfg_version = cfg[CFG_OFF(GT911_REG_CFG_VERSION)];
	info->x_max = get_le16(cfg + CFG_OFF(GT911_REG_X_MAX));
	info->y_max = get_le16(cfg + CFG_OFF(GT911_REG_Y_MAX));
	info->touch_num = cfg[CFG_OFF(GT911_REG_TOUCH_NUM)] &
	    GT911_TOUCH_NUM_MASK;
	info->int_mode = cfg[CFG_OFF(GT911_REG_SW1)] & GT911_SW1_INT_MASK;
}

/*
 * Identifies the chip and reads its configuration into info. If the
 * address in use does not answer, tries the other one once: a panel whose
 * INT line does not reach the host picks its own address. Only a GT911
 * ("911") is accepted.
 *
 * Returns 0; EIO or another bus error if neither address answers or a
 * read fails; ENODEV for another chip (its ID is in info->product); or
 * EBADMSG if the configuration's checksum is wrong, its version is 0 or
 * its touch number is not 1..5. After EBADMSG, info holds the fields as
 * read and gt911_read_report() works, but gt911_configure() refuses to
 * write.
 */
int
gt911_probe(struct gt911 *dev, struct gt911_info *info)
{
	uint8_t id[GT911_ID_LEN], *cfg;
	int error;

	memset(info, 0, sizeof(*info));
	dev->cfg_ok = false;
	dev->touch_num = GT911_MAX_POINTS;

	error = read_regs(dev, GT911_REG_PRODUCT_ID, id, sizeof(id));
	if (error == EIO) {
		dev->addr = dev->addr == GT911_ADDR_LOW ? GT911_ADDR_HIGH :
							  GT911_ADDR_LOW;
		error = read_regs(dev, GT911_REG_PRODUCT_ID, id, sizeof(id));
		if (error != 0)
			dev->addr = dev->cfg.addr;
	}
	if (error != 0)
		return (error);

	info->addr = dev->addr;
	memcpy(info->product, id, GT911_PRODUCT_ID_LEN);
	info->product[GT911_PRODUCT_ID_LEN] = '\0';
	info->fw_version = get_le16(
	    id + (GT911_REG_FW_VERSION - GT911_REG_PRODUCT_ID));
	info->vendor_id = id[GT911_REG_VENDOR_ID - GT911_REG_PRODUCT_ID];
	if (memcmp(id, "911", GT911_PRODUCT_ID_LEN) != 0)
		return (ENODEV);

	cfg = dev->cfg_blk;
	error = read_regs(dev, GT911_CFG_FIRST, cfg, sizeof(dev->cfg_blk));
	if (error != 0)
		return (error);
	info_from_cfg(info, cfg);
	if (info->cfg_version == 0 ||
	    gt911_cfg_checksum(cfg) != cfg[GT911_CFG_LEN] ||
	    info->touch_num == 0 || info->touch_num > GT911_MAX_POINTS)
		return (EBADMSG);

	dev->cfg_ok = true;
	dev->touch_num = info->touch_num;
	info->cfg_ok = true;
	return (0);
}

/*
 * Writes the fields set in the gt911_cfg into the chip's configuration,
 * only if cfg_write is set and only if one of them differs from what
 * gt911_probe() read: the chip keeps its configuration in flash. The
 * version byte stays as it is, since the chip takes a configuration of
 * the same version when its contents changed (PG 3.2). The block goes out
 * in one transfer with a new checksum and Config_Fresh set (PG 4.4), and
 * is read back.
 *
 * Returns 0 (info->cfg_written says whether anything was written),
 * EBADMSG if the configuration read at probe was not valid, EIO if the
 * chip does not show the new configuration afterwards, or a bus error.
 */
int
gt911_configure(struct gt911 *dev, struct gt911_info *info)
{
	uint8_t buf[2 + GT911_CFG_LEN + 2], back[GT911_CFG_LEN + 1], *cfg;
	const struct gt911_cfg *want;
	uint8_t *p;
	int error;

	info->cfg_written = false;
	want = &dev->cfg;
	if (!want->cfg_write)
		return (0);
	if (!dev->cfg_ok)
		return (EBADMSG);

	put_reg(buf, GT911_CFG_FIRST);
	cfg = buf + 2;
	memcpy(cfg, dev->cfg_blk, GT911_CFG_LEN);
	if (want->x_max != 0)
		put_le16(cfg + CFG_OFF(GT911_REG_X_MAX), want->x_max);
	if (want->y_max != 0)
		put_le16(cfg + CFG_OFF(GT911_REG_Y_MAX), want->y_max);
	if (want->touch_num != 0) {
		p = cfg + CFG_OFF(GT911_REG_TOUCH_NUM);
		*p = (uint8_t)((*p & ~GT911_TOUCH_NUM_MASK) | want->touch_num);
	}
	if (want->int_mode != GT911_INT_MODE_KEEP) {
		p = cfg + CFG_OFF(GT911_REG_SW1);
		*p = (uint8_t)((*p & ~GT911_SW1_INT_MASK) | want->int_mode);
	}
	if (memcmp(cfg, dev->cfg_blk, GT911_CFG_LEN) == 0)
		return (0);

	cfg[GT911_CFG_LEN] = gt911_cfg_checksum(cfg);
	cfg[GT911_CFG_LEN + 1] = 1;
	if ((error = xfer(dev, buf, sizeof(buf), NULL, 0)) != 0)
		return (error);
	dev->cnt.cfg_writes++;

	error = read_regs(dev, GT911_CFG_FIRST, back, sizeof(back));
	if (error != 0)
		return (error);
	if (memcmp(back, cfg, sizeof(back)) != 0)
		return (EIO);

	memcpy(dev->cfg_blk, cfg, GT911_CFG_LEN + 1);
	info_from_cfg(info, cfg);
	dev->touch_num = info->touch_num;
	info->cfg_written = true;
	return (0);
}

/*
 * Arms the ESD check: the chip clears ESD_Check when it initialises, so a
 * 0 read later means it re-initialised itself (PG 3.1). Returns 0 or a
 * bus error.
 */
int
gt911_esd_arm(struct gt911 *dev)
{
	return (write_reg(dev, GT911_REG_ESD_CHECK, GT911_ESD_ARMED));
}

/*
 * Reads ESD_Check. *reset_seen is true if it reads 0: the chip has
 * re-initialised since gt911_esd_arm() and has its flash configuration
 * again. Returns 0 or a bus error (then *reset_seen is false).
 */
int
gt911_esd_check(struct gt911 *dev, bool *reset_seen)
{
	uint8_t v;
	int error;

	*reset_seen = false;
	if ((error = read_regs(dev, GT911_REG_ESD_CHECK, &v, 1)) != 0)
		return (error);
	if (v == 0) {
		*reset_seen = true;
		dev->cnt.esd_resets++;
	}
	return (0);
}

/*
 * Reads one coordinate report: the status byte and every point the chip
 * may report in one transfer (PG 3.3), then clears the status. The status
 * is cleared only after a good read: while it is set the chip keeps the
 * report and pulses INT again (PG 5), so a failed read loses nothing.
 *
 * Returns 0 with rep->ready false if no report was ready (the status is
 * left alone); 0 with the report in rep; EBADMSG, with no points, for a
 * report that counts more points than the chip may have (it is cleared
 * and dropped); or the bus error of the read. A failed clear is counted
 * in xfer_errors but the report is still returned: the chip then
 * announces the same report again.
 */
int
gt911_read_report(struct gt911 *dev, struct gt911_report *rep)
{
	uint8_t raw[GT911_REPORT_LEN];
	int error;

	error = read_regs(dev, GT911_REG_STATUS, raw,
	    1 + (size_t)GT911_POINT_LEN * dev->touch_num);
	if (error != 0) {
		memset(rep, 0, sizeof(*rep));
		return (error);
	}
	error = gt911_parse_report(raw, dev->touch_num, rep);
	if (!rep->ready) {
		dev->cnt.not_ready++;
		return (0);
	}
	if (error == EBADMSG)
		dev->cnt.bad_frames++;
	else if (rep->large)
		dev->cnt.large++;
	(void)write_reg(dev, GT911_REG_STATUS, 0);
	return (error);
}

void
gt911_get_counters(const struct gt911 *dev, struct gt911_counters *cnt)
{
	*cnt = dev->cnt;
}
