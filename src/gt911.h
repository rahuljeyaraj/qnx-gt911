/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The GT911 protocol layer: reset and address selection, probe,
 * configuration, coordinate reports and the ESD check. Portable C99. It
 * reaches the chip only through struct gt911_bus_ops, so the same code
 * runs on the QNX I2C and GPIO drivers and against the simulated chip in
 * the host tests. Not thread-safe: one thread calls it.
 */

#ifndef GT911_H
#define GT911_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gt911_reg.h"
#include "gt911_report.h"

enum gt911_pin {
	GT911_PIN_LOW,
	GT911_PIN_HIGH,
	GT911_PIN_INPUT, /* floating input: the GT911 has no pull (PG 1) */
};

/* How the protocol layer reaches the chip. Each function gets arg. */
struct gt911_bus_ops {
	/*
	 * One I2C transfer to the 7-bit address addr: write wlen bytes,
	 * then, if rlen > 0, a repeated start and read rlen bytes. Returns
	 * 0 or an errno value, EIO when the chip does not acknowledge.
	 */
	int (*xfer)(void *arg, uint8_t addr, const uint8_t *w, size_t wlen,
	    uint8_t *r, size_t rlen);
	/* Drives INT low or high, or makes it an input. */
	int (*int_pin)(void *arg, enum gt911_pin state);
	/* Drives RESET: true asserts it (low). */
	int (*rst_pin)(void *arg, bool assert);
	/* Waits at least us microseconds. */
	void (*delay_us)(void *arg, uint32_t us);
};

/* Keep the chip's INT mode (gt911_cfg.int_mode). */
#define GT911_INT_MODE_KEEP (-1)

/* What the driver is asked to do, from the mtouch.conf options. */
struct gt911_cfg {
	uint8_t addr;	   /* GT911_ADDR_LOW or GT911_ADDR_HIGH */
	bool cfg_write;	   /* may write the chip's configuration */
	uint16_t x_max;	   /* 0: keep the chip's */
	uint16_t y_max;	   /* 0: keep the chip's */
	uint8_t touch_num; /* 0: keep the chip's, else 1..5 */
	int int_mode;	   /* GT911_INT_MODE_KEEP, or GT911_SW1_INT_* */
};

/* What the chip reported at probe, updated by gt911_configure(). */
struct gt911_info {
	char product[5]; /* product ID as read, NUL-terminated */
	uint8_t addr;	 /* the address that answered */
	uint16_t fw_version;
	uint8_t vendor_id;
	uint8_t cfg_version;
	uint16_t x_max;
	uint16_t y_max;
	uint8_t touch_num;
	uint8_t int_mode; /* GT911_SW1_INT_* */
	bool cfg_ok;	  /* checksum and fields are valid */
	bool cfg_written; /* gt911_configure() wrote it */
};

struct gt911_counters {
	uint32_t xfer_errors; /* failed I2C transfers */
	uint32_t bad_frames;  /* reports with more points than allowed */
	uint32_t not_ready;   /* report reads with no report ready */
	uint32_t large;	      /* reports with the large-touch bit */
	uint32_t cfg_writes;  /* configuration blocks written */
	uint32_t esd_resets;  /* ESD checks that saw a re-init */
};

/* One GT911. Owned by the caller; the fields are private to gt911.c. */
struct gt911 {
	const struct gt911_bus_ops *ops;
	void *arg;
	struct gt911_cfg cfg;
	uint8_t addr;	   /* address in use */
	uint8_t touch_num; /* points the chip may report */
	bool cfg_ok;	   /* cfg_blk is valid */
	/* Configuration, checksum and Config_Fresh as read at probe. */
	uint8_t cfg_blk[GT911_CFG_LEN + 2];
	struct gt911_counters cnt;
};

int gt911_init(struct gt911 *dev, const struct gt911_bus_ops *ops, void *arg,
    const struct gt911_cfg *cfg);
int gt911_reset(struct gt911 *dev);
int gt911_probe(struct gt911 *dev, struct gt911_info *info);
int gt911_configure(struct gt911 *dev, struct gt911_info *info);
int gt911_esd_arm(struct gt911 *dev);
int gt911_esd_check(struct gt911 *dev, bool *reset_seen);
int gt911_read_report(struct gt911 *dev, struct gt911_report *rep);
void gt911_get_counters(const struct gt911 *dev, struct gt911_counters *cnt);

#endif /* GT911_H */
