/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The mtouch plug-in: the entry points mtouch calls when it loads and
 * unloads libmtouch-gt911.so, the driver options from the "options" line
 * of mtouch.conf, and the attachment to the mtouch device.
 *
 * This version does not talk to the touch controller: it attaches with the
 * size given in the options and reports no touches.
 */

#include <errno.h>
#include <input/mtouch_driver.h>
#include <input/mtouch_log.h>
#include <input/parseopts.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gt911_reg.h"
#include "version.h"

/* Name in the log lines; mtouch prints it as "gt911[INFO]: ...". */
#define GT911_DEVNAME "gt911"

#define GT911_EXPORT  __attribute__((visibility("default")))

/* Default touch size before mtouch.conf's scaling, in touch units. */
#define GT911_DEF_WIDTH	 800
#define GT911_DEF_HEIGHT 480

/* QNX's rpi_gpio serves GPIO 0 to 27, the pins on the 40-pin header. */
#define GT911_GPIO_MAX 27

/* Thread priorities a QNX thread may have. */
#define GT911_PRIO_MIN 1
#define GT911_PRIO_MAX 255

/* The driver options; config/mtouch.conf.example describes each one. */
struct gt911_opts {
	char i2c[PATH_MAX];
	unsigned int addr;
	unsigned int int_gpio;
	unsigned int rst_gpio;
	unsigned int width;
	unsigned int height;
	unsigned int swap_xy;
	unsigned int invert_x;
	unsigned int invert_y;
	unsigned int max_touch;
	unsigned int cfg_write;
	unsigned int x_max; /* 0: keep the chip's */
	unsigned int y_max; /* 0: keep the chip's */
	int int_mode;	    /* -1: keep the chip's */
	unsigned int priority;
	unsigned int verbose;
};

struct gt911_dev {
	struct gt911_opts opts;
	struct mtouch_device *mtouch;
	bool opt_error; /* set by set_option() */
};

/* mtouch looks these up by name; no header declares them. */
GT911_EXPORT void *mtouch_driver_init(const char *options);
GT911_EXPORT void mtouch_driver_fini(void *arg);

static void
set_defaults(struct gt911_opts *o)
{
	memset(o, 0, sizeof(*o));
	strcpy(o->i2c, "/dev/i2c1");
	o->addr = GT911_ADDR_LOW;
	o->int_gpio = 4;
	o->rst_gpio = 27;
	o->width = GT911_DEF_WIDTH;
	o->height = GT911_DEF_HEIGHT;
	o->max_touch = GT911_MAX_POINTS;
	o->int_mode = -1;
	o->priority = 21;
}

/*
 * Parses value as an unsigned number from lo to hi into *out. Returns 0, or
 * EINVAL after logging why.
 */
static int
parse_range(const char *option, const char *value, unsigned int lo,
    unsigned int hi, unsigned int *out)
{
	unsigned int v;

	if (input_parse_unsigned(option, value, &v) != 0 || v < lo || v > hi) {
		mtouch_error(GT911_DEVNAME,
		    "%s=%s: must be a number from %u to %u", option, value, lo,
		    hi);
		return (EINVAL);
	}
	*out = v;
	return (0);
}

/* Parses a 0/1 option into *out. Returns 0, or EINVAL after logging why. */
static int
parse_flag(const char *option, const char *value, unsigned int *out)
{
	unsigned int v;

	if (input_parse_bool(option, value, &v) != 0) {
		mtouch_error(GT911_DEVNAME, "%s=%s: must be 0 or 1", option,
		    value);
		return (EINVAL);
	}
	*out = v != 0;
	return (0);
}

static int
parse_option(struct gt911_opts *o, const char *option, const char *value)
{
	unsigned int v;
	int error;

	if (strcmp(option, "i2c") == 0) {
		if (value[0] != '/' || strlen(value) >= sizeof(o->i2c)) {
			mtouch_error(GT911_DEVNAME,
			    "i2c=%s: must be a device path", value);
			return (EINVAL);
		}
		strcpy(o->i2c, value);
		return (0);
	}
	if (strcmp(option, "addr") == 0) {
		error = parse_range(option, value, 0, 0x7f, &v);
		if (error != 0)
			return (error);
		if (v != GT911_ADDR_LOW && v != GT911_ADDR_HIGH) {
			mtouch_error(GT911_DEVNAME,
			    "addr=%s: must be 0x%02x or 0x%02x", value,
			    GT911_ADDR_LOW, GT911_ADDR_HIGH);
			return (EINVAL);
		}
		o->addr = v;
		return (0);
	}
	if (strcmp(option, "int_gpio") == 0)
		return (parse_range(option, value, 0, GT911_GPIO_MAX,
		    &o->int_gpio));
	if (strcmp(option, "rst_gpio") == 0)
		return (parse_range(option, value, 0, GT911_GPIO_MAX,
		    &o->rst_gpio));
	if (strcmp(option, "width") == 0)
		return (parse_range(option, value, 1, UINT16_MAX, &o->width));
	if (strcmp(option, "height") == 0)
		return (parse_range(option, value, 1, UINT16_MAX, &o->height));
	if (strcmp(option, "swap_xy") == 0)
		return (parse_flag(option, value, &o->swap_xy));
	if (strcmp(option, "invert_x") == 0)
		return (parse_flag(option, value, &o->invert_x));
	if (strcmp(option, "invert_y") == 0)
		return (parse_flag(option, value, &o->invert_y));
	if (strcmp(option, "max_touch") == 0)
		return (parse_range(option, value, 1, GT911_MAX_POINTS,
		    &o->max_touch));
	if (strcmp(option, "cfg_write") == 0)
		return (parse_flag(option, value, &o->cfg_write));
	if (strcmp(option, "x_max") == 0)
		return (parse_range(option, value, 1, UINT16_MAX, &o->x_max));
	if (strcmp(option, "y_max") == 0)
		return (parse_range(option, value, 1, UINT16_MAX, &o->y_max));
	if (strcmp(option, "int_mode") == 0) {
		error = parse_range(option, value, GT911_SW1_INT_RISING,
		    GT911_SW1_INT_HIGH, &v);
		if (error == 0)
			o->int_mode = (int)v;
		return (error);
	}
	if (strcmp(option, "priority") == 0)
		return (parse_range(option, value, GT911_PRIO_MIN,
		    GT911_PRIO_MAX, &o->priority));
	if (strcmp(option, "verbose") == 0)
		return (parse_flag(option, value, &o->verbose));

	mtouch_error(GT911_DEVNAME, "unknown option '%s'", option);
	return (EINVAL);
}

/*
 * Called by input_parseopts() for each key=value pair. input_parseopts()
 * does not report errors to its caller, so they are recorded in the
 * device.
 */
static int
set_option(const char *option, const char *value, void *arg)
{
	struct gt911_dev *dev = arg;

	if (parse_option(&dev->opts, option, value) != 0) {
		dev->opt_error = true;
		return (-1);
	}
	return (0);
}

/* Checks the options against each other. Returns 0 or EINVAL. */
static int
check_opts(const struct gt911_opts *o)
{
	if (o->int_gpio == o->rst_gpio) {
		mtouch_error(GT911_DEVNAME, "int_gpio and rst_gpio are both %u",
		    o->int_gpio);
		return (EINVAL);
	}
	return (0);
}

static void
log_opts(const struct gt911_opts *o)
{
	mtouch_info(GT911_DEVNAME,
	    "i2c=%s addr=0x%02x int_gpio=%u rst_gpio=%u width=%u height=%u",
	    o->i2c, o->addr, o->int_gpio, o->rst_gpio, o->width, o->height);
	mtouch_info(GT911_DEVNAME,
	    "swap_xy=%u invert_x=%u invert_y=%u max_touch=%u priority=%u",
	    o->swap_xy, o->invert_x, o->invert_y, o->max_touch, o->priority);
	mtouch_info(GT911_DEVNAME, "cfg_write=%u x_max=%u y_max=%u int_mode=%d",
	    o->cfg_write, o->x_max, o->y_max, o->int_mode);
}

/*
 * mtouch callbacks. mtouch calls them while it handles a packet; the
 * plug-in sends no packets yet, so every contact is reported up.
 */
static int
get_contact_id(void *packet, uint8_t digit_idx, uint32_t *contact_id, void *arg)
{
	(void)packet;
	(void)arg;
	*contact_id = digit_idx;
	return (EOK);
}

static int
is_contact_down(void *packet, uint8_t digit_idx, int *valid, void *arg)
{
	(void)packet;
	(void)digit_idx;
	(void)arg;
	*valid = 0;
	return (EOK);
}

static int
get_coords(void *packet, uint8_t digit_idx, int32_t *x, int32_t *y, void *arg)
{
	(void)packet;
	(void)digit_idx;
	(void)arg;
	*x = 0;
	*y = 0;
	return (EOK);
}

static int
get_down_count(void *packet, uint32_t *down_count, void *arg)
{
	(void)packet;
	(void)arg;
	*down_count = 0;
	return (EOK);
}

/*
 * Called by mtouch, on its own thread, when it loads the plug-in. options
 * is the "options" value of the mtouch.conf section, or NULL. Returns the
 * device handle that mtouch passes to mtouch_driver_fini(), or NULL if the
 * options are wrong or the attachment fails.
 */
void *
mtouch_driver_init(const char *options)
{
	mtouch_driver_funcs_t funcs = {
		.get_contact_id = get_contact_id,
		.is_contact_down = is_contact_down,
		.get_coords = get_coords,
		.get_down_count = get_down_count,
	};
	mtouch_driver_params_t params;
	struct gt911_dev *dev;

	dev = calloc(1, sizeof(*dev));
	if (dev == NULL) {
		mtouch_error(GT911_DEVNAME, "out of memory");
		return (NULL);
	}
	set_defaults(&dev->opts);
	if (options != NULL)
		input_parseopts(options, set_option, dev);
	if (dev->opt_error || check_opts(&dev->opts) != 0)
		goto out_free;
	if (dev->opts.verbose)
		log_opts(&dev->opts);

	memset(&params, 0, sizeof(params));
	params.capabilities = MTOUCH_CAPABILITIES_CONTACT_ID |
	    MTOUCH_CAPABILITIES_COORDS | MTOUCH_CAPABILITIES_CONTACT_COUNT;
	params.flags = 0;
	params.max_touchpoints = dev->opts.max_touch;
	params.width = dev->opts.width;
	params.height = dev->opts.height;
	dev->mtouch = mtouch_driver_attach(&params, &funcs);
	if (dev->mtouch == NULL) {
		mtouch_error(GT911_DEVNAME, "cannot attach to mtouch");
		goto out_free;
	}

	mtouch_info(GT911_DEVNAME, "driver %s, %ux%u, %u points", GT911_VERSION,
	    dev->opts.width, dev->opts.height, dev->opts.max_touch);
	return (dev);

out_free:
	mtouch_error(GT911_DEVNAME, "driver %s not started", GT911_VERSION);
	free(dev);
	return (NULL);
}

/*
 * Called by mtouch, on its own thread, when it unloads the plug-in, with
 * the handle mtouch_driver_init() returned.
 */
void
mtouch_driver_fini(void *arg)
{
	struct gt911_dev *dev = arg;

	if (dev == NULL)
		return;
	mtouch_driver_detach(dev->mtouch);
	free(dev);
}
