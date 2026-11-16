/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The mtouch plug-in: the entry points mtouch calls when it loads and
 * unloads libmtouch-gt911.so, the driver options from the "options" line
 * of mtouch.conf, and the event thread that runs the driver core
 * (gt911_core.c) on the events of the platform layer.
 *
 * mtouch's own thread runs mtouch_driver_init() and mtouch_driver_fini().
 * Between the two, one event thread owns the chip. It waits for an INT
 * edge, the periodic tick, the poll timer or a stop request, and hands
 * each to the core, which reads the reports and recovers from faults.
 * The core passes every slot to mtouch in one packet through the hooks
 * below; mtouch calls the callbacks from inside
 * mtouch_driver_process_packet(), on the event thread, so they read the
 * packet without a lock.
 *
 * In a build with SIM=1, the option backend=sim puts the simulated GT911
 * (gt911_simdev.c) in place of the I2C and GPIO drivers.
 */

#include <errno.h>
#include <fcntl.h>
#include <input/mtouch_driver.h>
#include <input/mtouch_log.h>
#include <input/parseopts.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "gt911.h"
#include "gt911_contacts.h"
#include "gt911_core.h"
#include "gt911_qnx.h"
#include "gt911_reg.h"
#include "version.h"
#ifdef GT911_SIM
#include "gt911_simdev.h"
#endif

/* Name in the log lines; mtouch prints it as "gt911[INFO]: ...". */
#define GT911_DEVNAME "gt911"

#define GT911_EXPORT  __attribute__((visibility("default")))

/* QNX's rpi_gpio serves GPIO 0 to 27, the pins on the 40-pin header. */
#define GT911_GPIO_MAX 27

/* Thread priorities a QNX thread may have. */
#define GT911_PRIO_MIN 1
#define GT911_PRIO_MAX 255

/*
 * At boot, mtouch can start before the I2C and GPIO resource managers;
 * init waits this long for their paths.
 */
#define GT911_PATH_WAIT_MS 10000
#define GT911_GPIO_PATH	   "/dev/gpio/msg"

/*
 * Period of the tick that runs the ESD check (PG 3.1), looks for
 * reports INT did not announce, and retries a chip that is not
 * answering.
 */
#define GT911_TICK_MS 1000

#ifdef GT911_SIM
/* Scan period of the simulated chip. */
#define GT911_SIMTICK_MS 10
/* Largest sim_script or sim_ctl file. */
#define GT911_SIM_FILE_MAX 8192
#endif

enum gt911_backend {
	GT911_BACKEND_I2C,
	GT911_BACKEND_SIM,
};

/* The driver options; config/mtouch.conf.example describes each one. */
struct gt911_opts {
	char i2c[PATH_MAX];
	unsigned int addr;
	unsigned int int_gpio;
	unsigned int rst_gpio;
	unsigned int width;  /* 0: the chip's */
	unsigned int height; /* 0: the chip's */
	unsigned int swap_xy;
	unsigned int invert_x;
	unsigned int invert_y;
	unsigned int max_touch; /* 0: the chip's */
	unsigned int cfg_write;
	unsigned int x_max; /* 0: keep the chip's */
	unsigned int y_max; /* 0: keep the chip's */
	int int_mode;	    /* -1: keep the chip's */
	unsigned int priority;
	unsigned int verbose;
	enum gt911_backend backend;
	char sim_script[PATH_MAX];
	char sim_ctl[PATH_MAX];
};

/* What mtouch reads through the callbacks: a copy of every slot. */
struct gt911_packet {
	uint8_t n;
	struct gt911_slot slot[GT911_MAX_POINTS];
};

struct gt911_dev {
	struct gt911_opts opts;
	bool opt_error; /* set by set_option() */

	struct gt911_qnx *q;
	const struct gt911_bus_ops *ops;
	void *ops_arg;
#ifdef GT911_SIM
	struct gt911_simdev *sd; /* backend=sim */
	char simbuf[GT911_SIM_FILE_MAX];
#endif

	/* Event thread only, after init. */
	struct gt911_core core;
	struct mtouch_device *mtouch;
	pthread_t thread;
	pthread_t self; /* the event thread, as it sees itself */
	struct gt911_packet pkt;

	/*
	 * The callbacks check that mtouch calls them on the event thread
	 * from inside process_packet(), which lets them read pkt without a
	 * lock.
	 */
	atomic_bool in_packet;
	atomic_uint cb_outside;
	bool cb_outside_logged;
};

/* mtouch looks these up by name; no header declares them. */
GT911_EXPORT void *mtouch_driver_init(const char *options);
GT911_EXPORT void mtouch_driver_fini(void *arg);

static uint64_t
now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

static void
set_defaults(struct gt911_opts *o)
{
	memset(o, 0, sizeof(*o));
	strcpy(o->i2c, "/dev/i2c1");
	o->addr = GT911_ADDR_LOW;
	o->int_gpio = 4;
	o->rst_gpio = 27;
	o->int_mode = GT911_INT_MODE_KEEP;
	o->priority = 21;
	o->backend = GT911_BACKEND_I2C;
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

/* Copies an absolute path into out. Returns 0, or EINVAL after logging. */
static int
parse_path(const char *option, const char *value, char *out, size_t size)
{
	if (value[0] != '/' || strlen(value) >= size) {
		mtouch_error(GT911_DEVNAME, "%s=%s: must be an absolute path",
		    option, value);
		return (EINVAL);
	}
	strcpy(out, value);
	return (0);
}

static int
parse_backend(struct gt911_opts *o, const char *value)
{
	if (strcmp(value, "i2c") == 0) {
		o->backend = GT911_BACKEND_I2C;
		return (0);
	}
	if (strcmp(value, "sim") == 0) {
#ifdef GT911_SIM
		o->backend = GT911_BACKEND_SIM;
		return (0);
#else
		mtouch_error(GT911_DEVNAME,
		    "backend=sim: this driver was built without the "
		    "simulator (make SIM=1)");
		return (EINVAL);
#endif
	}
	mtouch_error(GT911_DEVNAME, "backend=%s: must be i2c or sim", value);
	return (EINVAL);
}

static int
parse_option(struct gt911_opts *o, const char *option, const char *value)
{
	unsigned int v;
	int error;

	if (strcmp(option, "i2c") == 0)
		return (parse_path(option, value, o->i2c, sizeof(o->i2c)));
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
	if (strcmp(option, "backend") == 0)
		return (parse_backend(o, value));
	if (strcmp(option, "sim_script") == 0)
		return (parse_path(option, value, o->sim_script,
		    sizeof(o->sim_script)));
	if (strcmp(option, "sim_ctl") == 0)
		return (
		    parse_path(option, value, o->sim_ctl, sizeof(o->sim_ctl)));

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
	if (o->backend != GT911_BACKEND_SIM &&
	    (o->sim_script[0] != '\0' || o->sim_ctl[0] != '\0')) {
		mtouch_error(GT911_DEVNAME,
		    "sim_script and sim_ctl need backend=sim");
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
	if (o->backend == GT911_BACKEND_SIM)
		mtouch_info(GT911_DEVNAME,
		    "backend=sim sim_script=%s sim_ctl=%s",
		    o->sim_script[0] != '\0' ? o->sim_script : "-",
		    o->sim_ctl[0] != '\0' ? o->sim_ctl : "-");
}

/* The settings of the driver core, from the options. */
static void
core_cfg(const struct gt911_opts *o, struct gt911_core_cfg *cc)
{
	memset(cc, 0, sizeof(*cc));
	cc->chip.addr = (uint8_t)o->addr;
	cc->chip.cfg_write = o->cfg_write != 0;
	cc->chip.x_max = (uint16_t)o->x_max;
	cc->chip.y_max = (uint16_t)o->y_max;
	/* Without cfg_write, max_touch only limits what is reported. */
	cc->chip.touch_num = o->cfg_write != 0 ? (uint8_t)o->max_touch : 0;
	cc->chip.int_mode = o->int_mode;
	cc->swap_xy = o->swap_xy != 0;
	cc->invert_x = o->invert_x != 0;
	cc->invert_y = o->invert_y != 0;
	cc->max_touch = (uint8_t)o->max_touch;
	cc->width = (uint16_t)o->width;
	cc->height = (uint16_t)o->height;
}

/*
 * The mtouch callbacks. packet is dev->pkt, filled in by h_packet();
 * digit_idx is the slot number, so the contact ID is too. A slot that is
 * free, or that shows a finger lifting in this packet, is not down; the
 * lifting one still has its last position.
 */
static void
check_cb(void *arg)
{
	struct gt911_dev *dev = arg;

	if (!atomic_load(&dev->in_packet) ||
	    !pthread_equal(pthread_self(), dev->self))
		atomic_fetch_add(&dev->cb_outside, 1);
}

static int
get_contact_id(void *packet, uint8_t digit_idx, uint32_t *contact_id, void *arg)
{
	(void)packet;
	check_cb(arg);
	*contact_id = digit_idx;
	return (EOK);
}

static int
is_contact_down(void *packet, uint8_t digit_idx, int *valid, void *arg)
{
	const struct gt911_packet *p = packet;

	check_cb(arg);
	*valid = digit_idx < p->n && p->slot[digit_idx].used &&
	    p->slot[digit_idx].down;
	return (EOK);
}

static int
get_coords(void *packet, uint8_t digit_idx, int32_t *x, int32_t *y, void *arg)
{
	const struct gt911_packet *p = packet;

	check_cb(arg);
	if (digit_idx < p->n) {
		*x = p->slot[digit_idx].x;
		*y = p->slot[digit_idx].y;
	} else {
		*x = 0;
		*y = 0;
	}
	return (EOK);
}

static int
get_down_count(void *packet, uint32_t *down_count, void *arg)
{
	const struct gt911_packet *p = packet;
	uint8_t i;

	check_cb(arg);
	*down_count = 0;
	for (i = 0; i < p->n; i++)
		if (p->slot[i].used && p->slot[i].down)
			(*down_count)++;
	return (EOK);
}

/* What mtouch is told about the touch area, from the core. */
static void
fill_params(const struct gt911_dev *dev, mtouch_driver_params_t *params)
{
	memset(params, 0, sizeof(*params));
	params->capabilities = MTOUCH_CAPABILITIES_CONTACT_ID |
	    MTOUCH_CAPABILITIES_COORDS | MTOUCH_CAPABILITIES_CONTACT_COUNT;
	params->flags = 0;
	params->max_touchpoints = dev->core.contacts.nslots;
	params->width = dev->core.width;
	params->height = dev->core.height;
}

/*
 * The core's hooks. They run on the event thread, or at init on
 * mtouch's thread before the event thread exists.
 */

/*
 * Passes every slot to mtouch in one packet: mtouch takes a contact that
 * is missing from a packet as lifted.
 */
static void
h_packet(void *arg, const struct gt911_contacts *c)
{
	struct gt911_dev *dev = arg;

	dev->pkt.n = c->nslots;
	memcpy(dev->pkt.slot, c->slot, sizeof(dev->pkt.slot));
	atomic_store(&dev->in_packet, true);
	mtouch_driver_process_packet(dev->mtouch, &dev->pkt, dev,
	    MTOUCH_PARSER_FLAG_NONE);
	atomic_store(&dev->in_packet, false);
}

/*
 * The size or slot count changed: a chip that was not there at init has
 * answered, or another panel was plugged in.
 */
static void
h_geometry(void *arg)
{
	struct gt911_dev *dev = arg;
	mtouch_driver_params_t params;
	struct mtouch_device *m;

	fill_params(dev, &params);
	m = mtouch_driver_device_update(dev->mtouch, &params);
	if (m == NULL)
		mtouch_error(GT911_DEVNAME,
		    "mtouch did not take the new touch area");
	else
		dev->mtouch = m;
}

static int
h_int_arm(void *arg, enum gt911_edge edge)
{
	struct gt911_dev *dev = arg;

#ifdef GT911_SIM
	if (dev->sd != NULL) {
		gt911_simdev_arm(dev->sd, edge != GT911_EDGE_NONE);
		return (0);
	}
#endif
	switch (edge) {
	case GT911_EDGE_RISING:
		return (gt911_qnx_int_arm(dev->q, GT911_QNX_EDGE_RISING));
	case GT911_EDGE_FALLING:
		return (gt911_qnx_int_arm(dev->q, GT911_QNX_EDGE_FALLING));
	default:
		return (gt911_qnx_int_arm(dev->q, GT911_QNX_EDGE_NONE));
	}
}

static int
h_poll(void *arg, bool on)
{
	struct gt911_dev *dev = arg;

	if (on)
		return (gt911_qnx_poll_start(dev->q, GT911_POLL_MS));
	return (gt911_qnx_poll_stop(dev->q));
}

/*
 * Some I2C drivers do not support a bus reset and refuse it; the chip's
 * own reset follows either way.
 */
static void
h_bus_reset(void *arg)
{
	struct gt911_dev *dev = arg;

	(void)gt911_qnx_i2c_bus_reset(dev->q);
}

static void
h_xfer_detail(void *arg, char *buf, size_t size)
{
	struct gt911_dev *dev = arg;

	snprintf(buf, size, " (I2C status 0x%x)", gt911_qnx_i2c_status(dev->q));
}

static void
h_log(void *arg, enum gt911_log_level level, const char *line)
{
	(void)arg;
	switch (level) {
	case GT911_LVL_INFO:
		mtouch_info(GT911_DEVNAME, "%s", line);
		break;
	case GT911_LVL_WARN:
		mtouch_warn(GT911_DEVNAME, "%s", line);
		break;
	default:
		mtouch_error(GT911_DEVNAME, "%s", line);
		break;
	}
}

static uint64_t
h_now_ms(void *arg)
{
	(void)arg;
	return (now_ms());
}

#ifdef GT911_SIM
/*
 * Reads a whole file into dev->simbuf. Returns 0, an errno value from
 * open() or read(), or EFBIG if it is larger than the buffer.
 */
static int
read_sim_file(struct gt911_dev *dev, const char *path, size_t *len)
{
	ssize_t r;
	size_t n;
	int error, fd;

	if ((fd = open(path, O_RDONLY)) == -1)
		return (errno);
	n = 0;
	error = 0;
	for (;;) {
		r = read(fd, dev->simbuf + n, sizeof(dev->simbuf) - n);
		if (r == -1 && errno == EINTR)
			continue;
		if (r == -1) {
			error = errno;
			break;
		}
		if (r == 0)
			break;
		n += (size_t)r;
		if (n == sizeof(dev->simbuf)) {
			error = EFBIG;
			break;
		}
	}
	close(fd);
	*len = n;
	return (error);
}

static void
log_sim_parse(const char *option, const char *path, int error, size_t line)
{
	if (error == E2BIG)
		mtouch_error(GT911_DEVNAME, "%s %s: more than %u lines", option,
		    path, SIM_SCRIPT_LINES);
	else
		mtouch_error(GT911_DEVNAME, "%s %s: line %zu is not a command",
		    option, path, line);
}

/*
 * The sim_ctl file, if it exists: its lines run now, next to the
 * scenario, and the file is deleted so that each one runs once. Event
 * thread, on a tick.
 */
static void
run_sim_ctl(struct gt911_dev *dev)
{
	const char *path = dev->opts.sim_ctl;
	size_t len, line;
	int error;

	error = read_sim_file(dev, path, &len);
	if (error == ENOENT)
		return;
	if (unlink(path) == -1) {
		mtouch_error(GT911_DEVNAME,
		    "sim_ctl %s: cannot delete it (%s); no longer read", path,
		    strerror(errno));
		dev->opts.sim_ctl[0] = '\0';
	}
	if (error != 0) {
		if (gt911_core_log_ok(&dev->core, GT911_LOG_SIM))
			mtouch_error(GT911_DEVNAME, "sim_ctl %s: %s", path,
			    strerror(error));
		return;
	}
	error = gt911_simdev_ctl(dev->sd, dev->simbuf, len, &line);
	if (error != 0) {
		if (gt911_core_log_ok(&dev->core, GT911_LOG_SIM))
			log_sim_parse("sim_ctl", path, error, line);
		return;
	}
	mtouch_info(GT911_DEVNAME, "sim_ctl: %zu command%s", dev->sd->ctl.n,
	    dev->sd->ctl.n == 1 ? "" : "s");
}
#endif /* GT911_SIM */

/*
 * The tick: the core's ESD check, INT watch or recovery retry, then the
 * sim_ctl file and the checks of this file.
 */
static void
on_tick(struct gt911_dev *dev)
{
	gt911_core_tick(&dev->core);
#ifdef GT911_SIM
	if (dev->sd != NULL && dev->opts.sim_ctl[0] != '\0')
		run_sim_ctl(dev);
#endif
	if (atomic_load(&dev->cb_outside) != 0 && !dev->cb_outside_logged) {
		mtouch_error(GT911_DEVNAME,
		    "mtouch called a callback outside process_packet");
		dev->cb_outside_logged = true;
	}
	if (dev->opts.verbose)
		gt911_core_log_counters_on_change(&dev->core);
}

/*
 * The event thread: owns the chip from the end of init to fini, and
 * handles one event at a time. It ends on the stop request from fini,
 * lifting any finger still down first.
 */
static void *
event_thread(void *arg)
{
	struct gt911_dev *dev = arg;
	enum gt911_qnx_event ev;
	bool running;
	int error;

	/*
	 * Set here, not from pthread_create(): this thread can run before
	 * pthread_create() returns.
	 */
	dev->self = pthread_self();
	running = true;
	while (running) {
		error = gt911_qnx_wait(dev->q, 0, &ev);
		if (error != 0) {
			mtouch_error(GT911_DEVNAME,
			    "waiting for events failed: %s; touch input stops",
			    strerror(error));
			break;
		}
		switch (ev) {
		case GT911_QNX_EV_INT:
			gt911_core_int(&dev->core);
			break;
		case GT911_QNX_EV_POLL:
			gt911_core_poll(&dev->core);
			break;
		case GT911_QNX_EV_TICK:
			on_tick(dev);
			break;
		case GT911_QNX_EV_SIMTICK:
#ifdef GT911_SIM
			if (dev->sd != NULL)
				gt911_simdev_scan(dev->sd);
#endif
			break;
		case GT911_QNX_EV_STOP:
			running = false;
			break;
		}
	}
	gt911_core_stop(&dev->core);
	return (NULL);
}

#ifdef GT911_SIM
static uint64_t
sim_now_us(void *arg)
{
	struct timespec ts;

	(void)arg;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}

static void
sim_sleep_us(void *arg, uint32_t us)
{
	struct timespec ts;

	(void)arg;
	ts.tv_sec = us / 1000000u;
	ts.tv_nsec = (long)(us % 1000000u) * 1000;
	while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
		;
}

/* A simulated INT pulse takes the path of an INT edge from rpi_gpio. */
static void
sim_int_event(void *arg)
{
	struct gt911_dev *dev = arg;

	(void)gt911_qnx_send(dev->q, GT911_QNX_EV_INT);
}

static int
open_sim(struct gt911_dev *dev)
{
	struct gt911_simdev_hooks h = {
		.now_us = sim_now_us,
		.sleep_us = sim_sleep_us,
		.int_event = sim_int_event,
		.arg = dev,
	};

	dev->sd = malloc(sizeof(*dev->sd));
	if (dev->sd == NULL) {
		mtouch_error(GT911_DEVNAME, "out of memory");
		return (ENOMEM);
	}
	gt911_simdev_init(dev->sd, &h);
	dev->ops = &gt911_simdev_bus_ops;
	dev->ops_arg = dev->sd;
	return (0);
}

/*
 * Starts the sim_script scenario, timed from now. It starts before the
 * chip does, so a scenario can begin with the panel unplugged.
 */
static int
start_sim_script(struct gt911_dev *dev)
{
	const char *path = dev->opts.sim_script;
	size_t len, line;
	int error;

	if (path[0] == '\0')
		return (0);
	error = read_sim_file(dev, path, &len);
	if (error != 0) {
		mtouch_error(GT911_DEVNAME, "sim_script %s: %s", path,
		    strerror(error));
		return (error);
	}
	error = gt911_simdev_script(dev->sd, dev->simbuf, len, &line);
	if (error != 0) {
		log_sim_parse("sim_script", path, error, line);
		return (error);
	}
	return (0);
}
#endif /* GT911_SIM */

static int
open_i2c(struct gt911_dev *dev)
{
	const struct gt911_opts *o = &dev->opts;
	int error;

	if ((error = gt911_qnx_wait_path(o->i2c, GT911_PATH_WAIT_MS)) != 0 ||
	    (error = gt911_qnx_wait_path(GT911_GPIO_PATH,
		 GT911_PATH_WAIT_MS)) != 0) {
		mtouch_error(GT911_DEVNAME, "%s or %s did not appear: %s",
		    o->i2c, GT911_GPIO_PATH, strerror(error));
		return (error);
	}
	if ((error = gt911_qnx_i2c_open(dev->q, o->i2c)) != 0) {
		mtouch_error(GT911_DEVNAME, "cannot open %s: %s", o->i2c,
		    strerror(error));
		return (error);
	}
	error = gt911_qnx_gpio_open(dev->q, o->int_gpio, o->rst_gpio);
	if (error != 0) {
		mtouch_error(GT911_DEVNAME,
		    "cannot take GPIO%u and GPIO%u through rpi_gpio: %s",
		    o->int_gpio, o->rst_gpio, strerror(error));
		return (error);
	}
	dev->ops = &gt911_qnx_bus_ops;
	dev->ops_arg = dev->q;
	return (0);
}

static void
close_backend(struct gt911_dev *dev)
{
	gt911_qnx_destroy(dev->q);
	dev->q = NULL;
#ifdef GT911_SIM
	free(dev->sd);
	dev->sd = NULL;
#endif
}

/*
 * Sets up the driver core and starts the chip. A chip that does not
 * answer leaves the core in RECOVERY, which is not an error. Returns 0,
 * or an error after logging it.
 */
static int
start_core(struct gt911_dev *dev)
{
	struct gt911_core_hooks h = {
		.packet = h_packet,
		.geometry = h_geometry,
		.int_arm = h_int_arm,
		.poll = h_poll,
		.bus_reset = NULL,
		.xfer_detail = NULL,
		.log = h_log,
		.now_ms = h_now_ms,
		.arg = dev,
	};
	struct gt911_core_cfg cc;
	int error;

	if (dev->opts.backend == GT911_BACKEND_I2C) {
		h.bus_reset = h_bus_reset;
		h.xfer_detail = h_xfer_detail;
	}
	core_cfg(&dev->opts, &cc);
	error = gt911_core_init(&dev->core, &cc, dev->ops, dev->ops_arg, &h);
	if (error != 0) {
		mtouch_error(GT911_DEVNAME, "bad settings: %s",
		    strerror(error));
		return (error);
	}
	return (gt911_core_start(&dev->core));
}

static int
start_thread(struct gt911_dev *dev)
{
	struct sched_param param;
	pthread_attr_t attr;
	int error;

	pthread_attr_init(&attr);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_getschedparam(&attr, &param);
	param.sched_priority = (int)dev->opts.priority;
	pthread_attr_setschedparam(&attr, &param);
	error = pthread_create(&dev->thread, &attr, event_thread, dev);
	pthread_attr_destroy(&attr);
	if (error != 0) {
		mtouch_error(GT911_DEVNAME,
		    "cannot start the event thread at priority %u: %s",
		    dev->opts.priority, strerror(error));
		return (error);
	}
	(void)pthread_setname_np(dev->thread, GT911_DEVNAME);
	return (0);
}

static void
log_started(const struct gt911_dev *dev)
{
	const struct gt911_core *c = &dev->core;
	const struct gt911_info *i = &c->info;
	const char *edge, *on;

	if (c->sm.state != GT911_ST_RUN) {
		mtouch_warn(GT911_DEVNAME,
		    "GT911 not answering yet; until it does, mtouch gets "
		    "%ux%u, %u points; driver %s",
		    c->width, c->height, c->contacts.nslots, GT911_VERSION);
		return;
	}
	edge = c->edge == GT911_EDGE_RISING ? "rising" : "falling";
	on = dev->opts.backend == GT911_BACKEND_SIM ? "the simulator" :
						      dev->opts.i2c;
	if (dev->opts.backend == GT911_BACKEND_SIM)
		mtouch_info(GT911_DEVNAME,
		    "GT911 fw %04x at 0x%02x on %s, %ux%u, %u points, INT %s, "
		    "driver %s",
		    i->fw_version, i->addr, on, c->width, c->height,
		    c->contacts.nslots, edge, GT911_VERSION);
	else
		mtouch_info(GT911_DEVNAME,
		    "GT911 fw %04x at 0x%02x on %s, %ux%u, %u points, INT %s "
		    "on GPIO%u, driver %s",
		    i->fw_version, i->addr, on, c->width, c->height,
		    c->contacts.nslots, edge, dev->opts.int_gpio,
		    GT911_VERSION);
}

/*
 * Called by mtouch, on its own thread, when it loads the plug-in. options
 * is the "options" value of the mtouch.conf section, or NULL. Starts the
 * chip, attaches to mtouch and starts the event thread. A chip that does
 * not answer yet does not stop it: the driver retries on every tick and
 * tells mtouch the real size once the chip answers. Returns the device
 * handle that mtouch passes to mtouch_driver_fini(), or NULL after
 * logging why the driver did not start (bad options, not a GT911, no
 * size known, or no system resources).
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
	int error;

	dev = calloc(1, sizeof(*dev));
	if (dev == NULL) {
		mtouch_error(GT911_DEVNAME, "out of memory");
		return (NULL);
	}
	atomic_init(&dev->in_packet, false);
	atomic_init(&dev->cb_outside, 0);
	set_defaults(&dev->opts);
	if (options != NULL)
		input_parseopts(options, set_option, dev);
	if (dev->opt_error || check_opts(&dev->opts) != 0)
		goto out_free;
	if (dev->opts.verbose)
		log_opts(&dev->opts);

	if ((error = gt911_qnx_create(&dev->q)) != 0) {
		mtouch_error(GT911_DEVNAME, "cannot create a channel: %s",
		    strerror(error));
		goto out_free;
	}
#ifdef GT911_SIM
	if (dev->opts.backend == GT911_BACKEND_SIM)
		error = open_sim(dev);
	else
#endif
		error = open_i2c(dev);
	if (error != 0)
		goto out_close;
#ifdef GT911_SIM
	if (dev->sd != NULL && start_sim_script(dev) != 0)
		goto out_close;
#endif
	/*
	 * The core arms the INT event when the chip starts. Events that
	 * arrive before the thread runs wait on the channel.
	 */
	if (start_core(dev) != 0)
		goto out_close;

	fill_params(dev, &params);
	dev->mtouch = mtouch_driver_attach(&params, &funcs);
	if (dev->mtouch == NULL) {
		mtouch_error(GT911_DEVNAME, "cannot attach to mtouch");
		goto out_close;
	}
	if ((error = gt911_qnx_tick_start(dev->q, GT911_TICK_MS)) != 0) {
		mtouch_error(GT911_DEVNAME, "cannot start the tick timer: %s",
		    strerror(error));
		goto out_detach;
	}
#ifdef GT911_SIM
	if (dev->sd != NULL &&
	    (error = gt911_qnx_simtick_start(dev->q, GT911_SIMTICK_MS)) != 0) {
		mtouch_error(GT911_DEVNAME, "cannot start the scan timer: %s",
		    strerror(error));
		goto out_detach;
	}
#endif
	if (start_thread(dev) != 0)
		goto out_detach;

	log_started(dev);
	return (dev);

out_detach:
	mtouch_driver_detach(dev->mtouch);
out_close:
	close_backend(dev);
out_free:
	mtouch_error(GT911_DEVNAME, "driver %s not started", GT911_VERSION);
	free(dev);
	return (NULL);
}

/*
 * Called by mtouch, on its own thread, when it unloads the plug-in, with
 * the handle mtouch_driver_init() returned. Stops the event thread, which
 * lifts any finger still down, then detaches and puts the pins back.
 */
void
mtouch_driver_fini(void *arg)
{
	struct gt911_dev *dev = arg;
	int error;

	if (dev == NULL)
		return;
	error = gt911_qnx_send(dev->q, GT911_QNX_EV_STOP);
	if (error != 0) {
		/* The thread is blocked receiving: a cancellation point. */
		mtouch_error(GT911_DEVNAME, "cannot stop the event thread: %s",
		    strerror(error));
		pthread_cancel(dev->thread);
	}
	pthread_join(dev->thread, NULL);
	mtouch_driver_detach(dev->mtouch);
	gt911_core_log_counters(&dev->core);
	close_backend(dev);
	free(dev);
}
