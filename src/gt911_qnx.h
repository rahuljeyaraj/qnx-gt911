/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * QNX platform layer: the I2C bus through the QNX I2C framework, the INT
 * and RESET pins through the rpi_gpio resource manager, and the events
 * the driver's event thread waits for (an INT edge, the periodic tick and
 * poll timers, a stop request).
 *
 * This header uses no QNX types. Only gt911_qnx.c includes the QNX
 * headers it needs. The layer logs nothing: functions return an errno
 * value and, where it helps, what the driver reported, for the caller to
 * log.
 *
 * Every function returns 0 or a positive errno value.
 */

#ifndef GT911_QNX_H
#define GT911_QNX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gt911.h"

struct gt911_qnx;

/*
 * The longest transfer: the register address, the configuration, its
 * checksum and Config_Fresh in one write (PG 3.2).
 */
#define GT911_QNX_XFER_MAX (2 + GT911_CFG_LEN + 2)

/* What gt911_qnx_wait() returns in *ev. */
enum gt911_qnx_event {
	GT911_QNX_EV_INT,     /* the armed edge on INT */
	GT911_QNX_EV_TICK,    /* the periodic tick timer */
	GT911_QNX_EV_POLL,    /* the poll timer */
	GT911_QNX_EV_STOP,    /* gt911_qnx_send(GT911_QNX_EV_STOP) */
	GT911_QNX_EV_SIMTICK, /* the simulator's scan timer (SIM builds) */
};

/* Which INT edge raises GT911_QNX_EV_INT. */
enum gt911_qnx_edge {
	GT911_QNX_EDGE_NONE,
	GT911_QNX_EDGE_RISING,
	GT911_QNX_EDGE_FALLING,
};

/* What the I2C driver reports about itself (DCMD_I2C_DRIVER_INFO). */
struct gt911_qnx_i2c_info {
	uint32_t speed_mode; /* I2C_SPEED_* bits from <hw/i2c.h> */
	uint32_t addr_mode;  /* I2C_ADDRFMT_* bits */
	uint32_t verbosity;
	uint32_t caps; /* I2C_CAPS_* bits */
};

/*
 * The bus operations for the protocol layer. Their argument is the
 * struct gt911_qnx. xfer needs gt911_qnx_i2c_open(), int_pin and rst_pin
 * need gt911_qnx_gpio_open().
 */
extern const struct gt911_bus_ops gt911_qnx_bus_ops;

/*
 * Waits until path exists, checking every 100 ms, for at most timeout_ms
 * milliseconds. Returns ETIMEDOUT if it does not appear. At boot, mtouch
 * can start before the I2C and GPIO resource managers. mtouch's thread,
 * at init.
 */
int gt911_qnx_wait_path(const char *path, uint32_t timeout_ms);

/*
 * Allocates the platform state and creates the private channel the
 * events arrive on. Touches no hardware. mtouch's thread, at init, before
 * the event thread exists.
 */
int gt911_qnx_create(struct gt911_qnx **qp);

/*
 * Releases everything gt911_qnx_create() and the _open() functions set
 * up: deletes the timers, closes the devices, puts the two pins back to
 * the functions they had before gt911_qnx_gpio_open() (their pulls stay
 * as set), and frees q. mtouch's thread, at fini, after the event thread
 * has stopped. q may be NULL.
 */
void gt911_qnx_destroy(struct gt911_qnx *q);

/*
 * Opens the I2C master device at path (such as /dev/i2c1). The bus speed
 * is left as the I2C driver was started: other devices on the bus share
 * it. mtouch's thread, at init.
 */
int gt911_qnx_i2c_open(struct gt911_qnx *q, const char *path);

/* Reads what the I2C driver reports about itself. Any thread. */
int gt911_qnx_i2c_info(struct gt911_qnx *q, struct gt911_qnx_i2c_info *info);

/*
 * Returns the I2C status bits (I2C_STATUS_* from <hw/i2c.h>) the driver
 * reported after the last failed transfer, or 0 if none failed or the
 * driver could not say. Event thread, after an xfer error.
 */
uint32_t gt911_qnx_i2c_status(const struct gt911_qnx *q);

/*
 * Asks the I2C driver to reset the bus controller (DCMD_I2C_BUS_RESET).
 * Returns the driver's errno value if it refuses, which includes drivers
 * that do not support it. Event thread, in recovery.
 */
int gt911_qnx_i2c_bus_reset(struct gt911_qnx *q);

/*
 * Takes the two pins through rpi_gpio. rst_gpio becomes an output driven
 * low, so the chip stays in reset until gt911_reset() selects its
 * address; int_gpio becomes an input with its pull off (the GT911 has no
 * pull of its own, PG 1). No INT event is armed yet. rpi_gpio keeps one
 * event per pin, so EBUSY from gt911_qnx_int_arm() means another client
 * has int_gpio. mtouch's thread, at init.
 */
int gt911_qnx_gpio_open(struct gt911_qnx *q, unsigned int int_gpio,
    unsigned int rst_gpio);

/*
 * Makes edge on INT raise GT911_QNX_EV_INT, replacing the edge armed
 * before; GT911_QNX_EDGE_NONE disarms it. The edges the driver makes
 * itself while it drives INT during a reset also raise the event, so
 * disarm INT before gt911_reset() and arm it after. Event thread.
 */
int gt911_qnx_int_arm(struct gt911_qnx *q, enum gt911_qnx_edge edge);

/* Sets *high to the level of INT now. INT must be an input. Event thread. */
int gt911_qnx_int_level(struct gt911_qnx *q, bool *high);

/*
 * Starts a timer that sends GT911_QNX_EV_TICK every period_ms
 * milliseconds. Called once, at init.
 */
int gt911_qnx_tick_start(struct gt911_qnx *q, uint32_t period_ms);

/*
 * Starts a timer that sends GT911_QNX_EV_SIMTICK every period_ms
 * milliseconds: the scan period of the simulated GT911 in a SIM build.
 * Called once, at init.
 */
int gt911_qnx_simtick_start(struct gt911_qnx *q, uint32_t period_ms);

/*
 * Starts or stops the timer that sends GT911_QNX_EV_POLL every period_ms
 * milliseconds, for reading reports while INT edges do not arrive.
 * Starting it again changes the period. Event thread.
 */
int gt911_qnx_poll_start(struct gt911_qnx *q, uint32_t period_ms);
int gt911_qnx_poll_stop(struct gt911_qnx *q);

/*
 * Blocks until an event arrives and stores it in *ev, or returns
 * ETIMEDOUT after timeout_ms milliseconds (0 waits forever). Only the
 * event thread calls it.
 */
int gt911_qnx_wait(struct gt911_qnx *q, uint32_t timeout_ms,
    enum gt911_qnx_event *ev);

/*
 * Queues ev for the event thread as if it had happened: fini sends
 * GT911_QNX_EV_STOP. Any thread; takes no lock and does not block.
 */
int gt911_qnx_send(struct gt911_qnx *q, enum gt911_qnx_event ev);

#endif /* GT911_QNX_H */
