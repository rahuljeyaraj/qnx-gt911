/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A simulated GT911 touch controller, for the host tests and for the SIM
 * build of the plug-in. It is written from the GT911 Programming Guide (PG)
 * and datasheet alone, not from any driver, so that a driver that misreads
 * the guide fails a test instead of being matched by the same mistake.
 *
 * The model covers the reset pin, the INT pin as an address strap and as
 * the interrupt output, I2C register access, the configuration rules, the
 * coordinate report and a set of faults. Where the guide is silent the
 * model makes a choice; each one is marked "Not in the PG" below.
 *
 * Time is virtual: it moves only in sim_delay_us(). The chip scans only
 * when the caller runs sim_scan(). Not thread-safe; one caller at a time.
 */

#ifndef GT911_SIM_H
#define GT911_SIM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 7-bit I2C addresses, picked by the INT level at reset (PG 4.2). */
#define SIM_ADDR_LOW  0x5d
#define SIM_ADDR_HIGH 0x14

/* Configuration bytes 0x8047..0x80fe, then the checksum (PG 3.2). */
#define SIM_CFG_LEN 184

/* Fingers the touch engine can hold; the chip reports up to 5 (PG 3.2). */
#define SIM_MAX_FINGERS 10

/* Register window the model keeps: 0x8040..0x817f. */
#define SIM_REG_BASE 0x8040
#define SIM_REG_SPAN 0x140

/*
 * The minimum times of the reset and address-select sequence (PG 4.1,
 * 4.2, 4.3), in microseconds. sim_rst_pin() and sim_int_pin() count a
 * timing violation for each one the host breaks.
 */
#define SIM_T_RST_LOW_US   100	 /* RESET held low */
#define SIM_T_INT_SETUP_US 100	 /* INT at the address level before release */
#define SIM_T_INT_HOLD_US  5000	 /* INT unchanged after release */
#define SIM_T_INT_LOW_US   50000 /* INT low before it becomes an input */
#define SIM_T_CFG_WAIT_US  50000 /* INT an input before a config write */

/*
 * The time from the release of RESET until the chip answers on I2C. The
 * PG gives only an upper bound for the start of scanning (under 100 ms
 * after release, PG 4.1); the model uses that bound, so a host that is
 * fast enough here works on any chip. Not in the PG: whether I2C answers
 * earlier.
 */
#define SIM_BOOT_US 100000

/* How the host drives a pin. */
enum sim_pin {
	SIM_PIN_LOW,
	SIM_PIN_HIGH,
	SIM_PIN_INPUT, /* not driven: the host only reads it */
};

struct sim_counters {
	uint32_t timing_violations; /* PG minimums broken, see SIM_T_* */
	uint32_t addr_undefined;    /* RESET released with INT not driven */
	uint32_t resets;	    /* RESET asserted */
	uint32_t xfers;		    /* sim_xfer() calls */
	uint32_t nacks;		    /* transfers not acknowledged (EIO) */
	uint32_t bad_xfers;	    /* transfers too short to hold an address */
	uint32_t cfg_writes;	    /* configurations taken and kept in flash */
	uint32_t cfg_ignored;	    /* Config_Fresh set but refused */
	uint32_t scans;		    /* scan periods run while the chip runs */
	uint32_t reports;	    /* new coordinate reports loaded */
	uint32_t repulses;	    /* INT pulsed again for an unread report */
	uint32_t int_edges;	    /* interrupt pulses sent to the host */
	uint32_t status_clears;	    /* host cleared a ready status */
};

struct sim_finger {
	bool down;
	uint8_t id; /* track ID the chip reports */
	uint16_t x;
	uint16_t y;
	uint16_t size;
};

/* One simulated chip. Fields are read by tests; change them only here. */
struct gt911_sim {
	uint64_t now_us; /* virtual time */

	/* Pins as the host drives them. */
	bool rst_asserted;
	enum sim_pin int_drive;
	uint64_t rst_changed_us; /* last change of RESET */
	uint64_t int_changed_us; /* last change of INT by the host */
	uint64_t int_low_us;	 /* INT last driven low */
	uint64_t int_input_us;	 /* INT last made an input */
	bool released;		 /* RESET has been released at least once */
	uint64_t release_us;	 /* last release of RESET */
	bool selecting;		 /* from release until INT becomes an input */
	const char *violation;	 /* the last timing violation, for messages */

	/* Chip. */
	uint8_t addr;	  /* address picked at the last release */
	uint32_t boot_us; /* release to first I2C answer, SIM_BOOT_US */
	uint16_t ptr;	  /* register address pointer */
	uint8_t reg[SIM_REG_SPAN];
	uint8_t flash[SIM_CFG_LEN + 1]; /* configuration and checksum */
	uint8_t product[4];
	uint16_t fw_version;

	/* Touch engine. */
	struct sim_finger finger[SIM_MAX_FINGERS];
	bool changed;	   /* fingers changed since the last report */
	bool int_asserted; /* INT output at its active level */

	/* Faults. */
	uint32_t nack_next; /* transfers still to refuse */
	bool mute;	    /* no I2C answer, no scans, no INT */
	bool sda_stuck;	    /* no I2C answer until RESET is asserted */
	bool int_stuck;	    /* no INT pulses */
	bool int_open;	    /* INT not connected between host and chip */
	bool bad_count;	    /* next report counts 7 points */

	struct sim_counters cnt;
};

void sim_init(struct gt911_sim *s);
void sim_delay_us(struct gt911_sim *s, uint32_t us);

/* Pins and I2C: the same operations the driver's bus interface has. */
void sim_rst_pin(struct gt911_sim *s, bool assert);
void sim_int_pin(struct gt911_sim *s, enum sim_pin p);
bool sim_int_level(const struct gt911_sim *s);
int sim_xfer(struct gt911_sim *s, uint8_t addr, const uint8_t *w, size_t wlen,
    uint8_t *r, size_t rlen);
bool sim_running(const struct gt911_sim *s);

/* Touch engine. */
int sim_finger_down(struct gt911_sim *s, uint8_t id, uint16_t x, uint16_t y);
int sim_finger_move(struct gt911_sim *s, uint8_t id, uint16_t x, uint16_t y);
int sim_finger_size(struct gt911_sim *s, uint8_t id, uint16_t size);
int sim_finger_up(struct gt911_sim *s, uint8_t id);
void sim_scan(struct gt911_sim *s);

/* Chip contents and faults. */
void sim_set_product(struct gt911_sim *s, const char *id);
void sim_set_config(struct gt911_sim *s, const uint8_t *cfg);
void sim_fault_nack(struct gt911_sim *s, uint32_t n);
void sim_fault_mute(struct gt911_sim *s, bool on);
void sim_fault_esd(struct gt911_sim *s);
void sim_fault_sda_stuck(struct gt911_sim *s);
void sim_fault_int_stuck(struct gt911_sim *s, bool on);
void sim_fault_int_open(struct gt911_sim *s, bool on);
void sim_fault_int_storm(struct gt911_sim *s, uint32_t n);
void sim_fault_bad_count(struct gt911_sim *s);

#endif /* GT911_SIM_H */
