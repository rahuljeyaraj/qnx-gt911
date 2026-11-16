/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * gt911-check: checks the I2C bus and the two GPIO pins the driver uses,
 * through the driver's own QNX platform layer, before and after the
 * touch panel is wired, and reads the GT911 through the protocol layer.
 * See docs/hardware-setup.md.
 *
 * Every check prints one "pass:" or "FAIL:" line. The exit status is 0
 * only if every check passed, 1 if one failed and 2 for a usage error.
 */

#include <errno.h>
#include <getopt.h>
#include <hw/i2c.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "gt911.h"
#include "gt911_qnx.h"
#include "gt911_report.h"
#include "version.h"

#define DEFAULT_I2C	"/dev/i2c1"
#define DEFAULT_INT_PIN 4u
#define DEFAULT_RST_PIN 27u
#define DEFAULT_WATCH_S 10u
#define OPTSTRING	"d:a:i:r:t:"
#define GPIO_EVENT_PATH "/dev/gpio/msg"
#define MISSING_PATH	"/dev/gt911-check-missing"

/* Edges of each direction the gpio check makes. */
#define GPIO_EDGES 10
/* Times the jumper check toggles RESET. */
#define JUMPER_TOGGLES 4

/*
 * Longest wait for an event that should come at once, and how long to
 * watch for one that should not come at all. Generous, since they only
 * bound the wait.
 */
#define EVENT_WAIT_MS 100
#define QUIET_WAIT_MS 20
/* Timer period for the events check, and how long to wait for a path. */
#define TIMER_MS     10
#define PATH_WAIT_MS 300

struct opts {
	const char *i2c;
	unsigned int addr;
	unsigned int int_pin;
	unsigned int rst_pin;
	unsigned int watch_s;
};

static int failures;

static void check(bool ok, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

static void
check(bool ok, const char *fmt, ...)
{
	va_list ap;

	printf("%s: ", ok ? "pass" : "FAIL");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	if (!ok)
		failures++;
}

static const char *
err_str(int error)
{
	return (error == 0 ? "ok" : strerror(error));
}

static struct gt911_qnx *
create(void)
{
	struct gt911_qnx *q;
	int error;

	error = gt911_qnx_create(&q);
	if (error != 0) {
		fprintf(stderr, "gt911-check: %s\n", strerror(error));
		exit(1);
	}
	return (q);
}

static bool
i2c_open(struct gt911_qnx *q, const struct opts *o)
{
	int error;

	error = gt911_qnx_i2c_open(q, o->i2c);
	check(error == 0, "open %s: %s", o->i2c, err_str(error));
	return (error == 0);
}

static bool
gpio_open(struct gt911_qnx *q, const struct opts *o)
{
	int error;

	error = gt911_qnx_gpio_open(q, o->int_pin, o->rst_pin);
	check(error == 0, "take GPIO%u (INT) and GPIO%u (RESET): %s",
	    o->int_pin, o->rst_pin, err_str(error));
	return (error == 0);
}

/* Throws away events that are left over. */
static void
drain(struct gt911_qnx *q)
{
	enum gt911_qnx_event ev;

	while (gt911_qnx_wait(q, QUIET_WAIT_MS, &ev) == 0)
		;
}

static void
print_bits(uint32_t v, const uint32_t *bits, const char *const *names, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
		if ((v & bits[i]) != 0)
			printf(" %s", names[i]);
}

static void
print_i2c_status(uint32_t st)
{
	static const uint32_t bits[] = { I2C_STATUS_DONE, I2C_STATUS_ERROR,
		I2C_STATUS_NACK, I2C_STATUS_ARBL, I2C_STATUS_BUSY,
		I2C_STATUS_ABORT, I2C_STATUS_ADDR_NACK, I2C_STATUS_DATA_NACK };
	static const char *const names[] = { "DONE", "ERROR", "NACK", "ARBL",
		"BUSY", "ABORT", "ADDR_NACK", "DATA_NACK" };

	printf("I2C status after the failure: 0x%x", st);
	print_bits(st, bits, names, sizeof(bits) / sizeof(bits[0]));
	putchar('\n');
}

static int
cmd_info(const struct opts *o)
{
	static const uint32_t speed_bits[] = { I2C_SPEED_STANDARD,
		I2C_SPEED_FAST, I2C_SPEED_HIGH };
	static const char *const speed_names[] = { "standard", "fast", "high" };
	static const uint32_t addr_bits[] = { I2C_ADDRFMT_7BIT,
		I2C_ADDRFMT_10BIT };
	static const char *const addr_names[] = { "7-bit", "10-bit" };
	struct gt911_qnx_i2c_info info;
	struct gt911_qnx *q;
	int error;

	q = create();
	if (!i2c_open(q, o))
		goto out;
	error = gt911_qnx_i2c_info(q, &info);
	if (error == 0) {
		printf("speed modes: 0x%x", info.speed_mode);
		print_bits(info.speed_mode, speed_bits, speed_names, 3);
		printf("\naddress modes: 0x%x", info.addr_mode);
		print_bits(info.addr_mode, addr_bits, addr_names, 2);
		printf("\ncapabilities: 0x%x, stop forced between messages: "
		       "%s\n",
		    info.caps,
		    (info.caps & I2C_CAPS_FORCE_STOP) != 0 ? "yes" : "no");
		printf("verbosity: %u\n", info.verbosity);
	}
	check(error == 0, "read I2C driver information: %s", err_str(error));
out:
	gt911_qnx_destroy(q);
	return (0);
}

/* One read and one write to an address nothing answers on. */
static void
nack_xfers(struct gt911_qnx *q, const struct opts *o, const char *when)
{
	uint8_t w[3], r[4];
	int error;

	w[0] = GT911_REG_PRODUCT_ID >> 8;
	w[1] = GT911_REG_PRODUCT_ID & 0xff;
	error = gt911_qnx_bus_ops.xfer(q, (uint8_t)o->addr, w, 2, r, sizeof(r));
	check(error == EIO, "read at 0x%02x with nothing there%s: %s", o->addr,
	    when, error == 0 ? "a device answered" : strerror(error));
	if (error != 0)
		print_i2c_status(gt911_qnx_i2c_status(q));

	w[0] = GT911_REG_STATUS >> 8;
	w[1] = GT911_REG_STATUS & 0xff;
	w[2] = 0;
	error = gt911_qnx_bus_ops.xfer(q, (uint8_t)o->addr, w, sizeof(w), NULL,
	    0);
	check(error == EIO, "write at 0x%02x with nothing there%s: %s", o->addr,
	    when, error == 0 ? "a device answered" : strerror(error));
	if (error != 0)
		print_i2c_status(gt911_qnx_i2c_status(q));
}

static int
cmd_nack(const struct opts *o)
{
	struct gt911_qnx *q;
	int error;

	q = create();
	if (!i2c_open(q, o))
		goto out;
	nack_xfers(q, o, "");
	/*
	 * Drivers without a bus reset and a reset that failed give the
	 * same error, so this is information, not a check.
	 */
	error = gt911_qnx_i2c_bus_reset(q);
	printf("bus reset: %s\n", error == 0 ? "done" : strerror(error));
	nack_xfers(q, o, " after the bus reset");
out:
	gt911_qnx_destroy(q);
	return (0);
}

/*
 * Drives RESET to level and counts in *events the INT events that arrive
 * within wait_ms, and in *levels a read of INT that matches level.
 */
static int
drive(struct gt911_qnx *q, bool level, uint32_t wait_ms, unsigned int *events,
    unsigned int *levels)
{
	enum gt911_qnx_event ev;
	bool high;
	int error;

	error = gt911_qnx_bus_ops.rst_pin(q, !level);
	if (error != 0)
		return (error);
	while (gt911_qnx_wait(q, wait_ms, &ev) == 0) {
		if (ev == GT911_QNX_EV_INT) {
			(*events)++;
			break;
		}
	}
	if (gt911_qnx_int_level(q, &high) == 0 && high == level)
		(*levels)++;
	return (0);
}

/*
 * Makes GPIO_EDGES edges each way on RESET with edge armed on INT: those
 * of the armed direction must arrive, the others not.
 */
static int
gpio_edges(struct gt911_qnx *q, const struct opts *o, enum gt911_qnx_edge edge)
{
	unsigned int high_ev, levels, low_ev;
	bool rising;
	int error, i;

	rising = edge == GT911_QNX_EDGE_RISING;
	error = gt911_qnx_int_arm(q, edge);
	check(error == 0, "arm %s edges on GPIO%u: %s",
	    rising ? "rising" : "falling", o->int_pin, err_str(error));
	if (error != 0)
		return (error);
	drain(q);

	high_ev = low_ev = levels = 0;
	for (i = 0; i < GPIO_EDGES; i++) {
		error = drive(q, true, rising ? EVENT_WAIT_MS : QUIET_WAIT_MS,
		    &high_ev, &levels);
		if (error == 0)
			error = drive(q, false,
			    rising ? QUIET_WAIT_MS : EVENT_WAIT_MS, &low_ev,
			    &levels);
		if (error != 0)
			break;
	}
	check(error == 0, "drive GPIO%u: %s", o->rst_pin, err_str(error));
	check((rising ? high_ev : low_ev) == GPIO_EDGES,
	    "GPIO%u %s edges seen: %u of %u", o->int_pin,
	    rising ? "rising" : "falling", rising ? high_ev : low_ev,
	    GPIO_EDGES);
	check((rising ? low_ev : high_ev) == 0, "events on %s edges: %u",
	    rising ? "falling" : "rising", rising ? low_ev : high_ev);
	check(levels == 2 * GPIO_EDGES, "GPIO%u read as driven: %u of %u",
	    o->int_pin, levels, 2 * GPIO_EDGES);
	return (error);
}

static int
cmd_gpio(const struct opts *o)
{
	enum gt911_qnx_event ev;
	struct gt911_qnx *q;
	unsigned int events;
	int error, i;

	q = create();
	if (!gpio_open(q, o))
		goto out;
	if (gpio_edges(q, o, GT911_QNX_EDGE_RISING) != 0 ||
	    gpio_edges(q, o, GT911_QNX_EDGE_FALLING) != 0)
		goto out;

	error = gt911_qnx_int_arm(q, GT911_QNX_EDGE_NONE);
	check(error == 0, "disarm GPIO%u: %s", o->int_pin, err_str(error));
	if (error != 0)
		goto out;
	drain(q);
	events = 0;
	for (i = 0; i < 2 * GPIO_EDGES && error == 0; i++) {
		error = gt911_qnx_bus_ops.rst_pin(q, i % 2 == 0);
		while (gt911_qnx_wait(q, QUIET_WAIT_MS, &ev) == 0)
			events++;
	}
	check(error == 0 && events == 0, "events while disarmed: %u (%s)",
	    events, err_str(error));
out:
	gt911_qnx_destroy(q);
	return (0);
}

static void
expect_event(struct gt911_qnx *q, enum gt911_qnx_event want, const char *name)
{
	enum gt911_qnx_event ev;
	int error;

	error = gt911_qnx_wait(q, EVENT_WAIT_MS, &ev);
	check(error == 0 && ev == want, "%s event: %s", name,
	    error != 0	   ? strerror(error) :
		ev == want ? "ok" :
			     "wrong event");
}

static int
cmd_events(const struct opts *o)
{
	enum gt911_qnx_event ev;
	struct gt911_qnx *q;
	int error;

	error = gt911_qnx_wait_path(o->i2c, PATH_WAIT_MS);
	check(error == 0, "wait for %s: %s", o->i2c, err_str(error));
	error = gt911_qnx_wait_path(GPIO_EVENT_PATH, PATH_WAIT_MS);
	check(error == 0, "wait for " GPIO_EVENT_PATH ": %s", err_str(error));
	error = gt911_qnx_wait_path(MISSING_PATH, PATH_WAIT_MS);
	check(error == ETIMEDOUT, "wait for a path that does not exist: %s",
	    err_str(error));

	q = create();
	error = gt911_qnx_wait(q, QUIET_WAIT_MS, &ev);
	check(error == ETIMEDOUT, "wait with nothing sent: %s",
	    error == 0 ? "got an event" : strerror(error));

	error = gt911_qnx_send(q, GT911_QNX_EV_STOP);
	check(error == 0, "send stop: %s", err_str(error));
	expect_event(q, GT911_QNX_EV_STOP, "stop");
	error = gt911_qnx_send(q, GT911_QNX_EV_INT);
	check(error == 0, "send INT: %s", err_str(error));
	expect_event(q, GT911_QNX_EV_INT, "INT");

	error = gt911_qnx_poll_start(q, TIMER_MS);
	check(error == 0, "start poll timer: %s", err_str(error));
	expect_event(q, GT911_QNX_EV_POLL, "first poll");
	expect_event(q, GT911_QNX_EV_POLL, "second poll");
	error = gt911_qnx_poll_stop(q);
	check(error == 0, "stop poll timer: %s", err_str(error));
	drain(q);
	error = gt911_qnx_wait(q, 2 * TIMER_MS, &ev);
	check(error == ETIMEDOUT, "wait after the poll timer stopped: %s",
	    error == 0 ? "got an event" : strerror(error));

	error = gt911_qnx_tick_start(q, TIMER_MS);
	check(error == 0, "start tick timer: %s", err_str(error));
	expect_event(q, GT911_QNX_EV_TICK, "first tick");
	expect_event(q, GT911_QNX_EV_TICK, "second tick");
	gt911_qnx_destroy(q);
	return (0);
}

/*
 * The reset sequence drives INT and RESET at different levels (PG 4.2).
 * With the self-test jumper still between the two pins, that would make
 * two outputs drive one wire, so look for it first: INT that follows
 * every change of RESET means the jumper is there. Leaves RESET
 * asserted.
 */
static bool
no_jumper(struct gt911_qnx *q, const struct opts *o)
{
	unsigned int follows;
	bool high, level;
	int error, i;

	follows = 0;
	error = 0;
	for (i = 0; i < JUMPER_TOGGLES && error == 0; i++) {
		level = i % 2 == 0;
		error = gt911_qnx_bus_ops.rst_pin(q, !level);
		if (error == 0)
			error = gt911_qnx_int_level(q, &high);
		if (error == 0 && high == level)
			follows++;
	}
	if (error == 0)
		error = gt911_qnx_bus_ops.rst_pin(q, true);
	check(error == 0 && follows < JUMPER_TOGGLES,
	    "no wire between GPIO%u and GPIO%u: %s", o->rst_pin, o->int_pin,
	    error != 0 ? strerror(error) :
		follows < JUMPER_TOGGLES ?
			 "ok" :
			 "INT follows RESET, remove the self-test jumper");
	return (error == 0 && follows < JUMPER_TOGGLES);
}

static const char *
int_mode_name(unsigned int mode)
{
	switch (mode) {
	case GT911_SW1_INT_RISING:
		return ("rising edge");
	case GT911_SW1_INT_FALLING:
		return ("falling edge");
	case GT911_SW1_INT_LOW:
		return ("low level");
	default:
		return ("high level");
	}
}

/*
 * Takes the bus and the pins, resets the GT911 and reads its ID and
 * configuration. Returns true if the chip answered as a GT911.
 */
static bool
start(struct gt911_qnx *q, const struct opts *o, struct gt911 *dev,
    struct gt911_info *info)
{
	struct gt911_cfg cfg;
	int error;

	if (!i2c_open(q, o) || !gpio_open(q, o) || !no_jumper(q, o))
		return (false);

	memset(&cfg, 0, sizeof(cfg));
	cfg.addr = (uint8_t)o->addr;
	cfg.cfg_write = false;
	cfg.int_mode = GT911_INT_MODE_KEEP;
	error = gt911_init(dev, &gt911_qnx_bus_ops, q, &cfg);
	if (error == 0)
		error = gt911_reset(dev);
	check(error == 0, "reset the GT911 and select address 0x%02x: %s",
	    o->addr, err_str(error));
	if (error != 0)
		return (false);

	memset(info, 0, sizeof(*info));
	error = gt911_probe(dev, info);
	if (error == EIO)
		print_i2c_status(gt911_qnx_i2c_status(q));
	if (error == 0 || error == ENODEV || error == EBADMSG)
		printf("product \"%s\" at 0x%02x, firmware 0x%04x, "
		       "vendor 0x%02x\n",
		    info->product, info->addr, info->fw_version,
		    info->vendor_id);
	if (error == 0 || error == EBADMSG)
		printf("configuration '%c' (0x%02x): %ux%u, %u points, "
		       "INT %s\n",
		    info->cfg_version >= 'A' && info->cfg_version <= 'Z' ?
			info->cfg_version :
			'?',
		    info->cfg_version, info->x_max, info->y_max,
		    info->touch_num, int_mode_name(info->int_mode));
	check(error == 0, "probe GT911: %s",
	    error == ENODEV	 ? "not a GT911" :
		error == EBADMSG ? "configuration not valid" :
				   err_str(error));
	return (error == 0 || error == EBADMSG);
}

static int
cmd_id(const struct opts *o)
{
	struct gt911_info info;
	struct gt911 dev;
	struct gt911_qnx *q;

	q = create();
	(void)start(q, o, &dev, &info);
	gt911_qnx_destroy(q);
	return (0);
}

static int
cmd_config(const struct opts *o)
{
	uint8_t cfg[GT911_CFG_LEN + 1], w[2];
	struct gt911_info info;
	struct gt911 dev;
	struct gt911_qnx *q;
	uint8_t sum;
	size_t i;
	int error;

	q = create();
	if (!start(q, o, &dev, &info))
		goto out;
	w[0] = GT911_REG_CFG_VERSION >> 8;
	w[1] = GT911_REG_CFG_VERSION & 0xff;
	error = gt911_qnx_bus_ops.xfer(q, info.addr, w, sizeof(w), cfg,
	    sizeof(cfg));
	check(error == 0, "read the configuration: %s", err_str(error));
	if (error != 0)
		goto out;
	for (i = 0; i < GT911_CFG_LEN; i++)
		printf("%s%02x", i % 16 == 0 ? (i == 0 ? "" : "\n") : " ",
		    cfg[i]);
	putchar('\n');
	sum = gt911_cfg_checksum(cfg);
	check(sum == cfg[GT911_CFG_LEN],
	    "configuration checksum: 0x%02x read, 0x%02x computed",
	    cfg[GT911_CFG_LEN], sum);
out:
	gt911_qnx_destroy(q);
	return (0);
}

static void
print_report(const struct gt911_report *rep)
{
	unsigned int i;

	printf("%u point%s%s", rep->n, rep->n == 1 ? "" : "s",
	    rep->large ? ", large touch" : "");
	for (i = 0; i < rep->n; i++)
		printf("; id %u x %u y %u size %u", rep->pt[i].id, rep->pt[i].x,
		    rep->pt[i].y, rep->pt[i].size);
	putchar('\n');
}

static int
cmd_watch(const struct opts *o)
{
	struct gt911_counters cnt;
	struct gt911_report rep;
	struct gt911_info info;
	enum gt911_qnx_event ev;
	struct gt911 dev;
	struct gt911_qnx *q;
	struct timespec now, end;
	enum gt911_qnx_edge edge;
	unsigned int reports;
	uint32_t left_ms;
	int error;

	q = create();
	if (!start(q, o, &dev, &info))
		goto out;
	/* A level mode asserts INT at the edge into that level. */
	edge = info.int_mode == GT911_SW1_INT_RISING ||
		info.int_mode == GT911_SW1_INT_HIGH ?
	    GT911_QNX_EDGE_RISING :
	    GT911_QNX_EDGE_FALLING;
	error = gt911_qnx_int_arm(q, edge);
	check(error == 0, "arm INT: %s", err_str(error));
	if (error != 0)
		goto out;
	printf("touch the panel; watching for %u s\n", o->watch_s);

	reports = 0;
	clock_gettime(CLOCK_MONOTONIC, &end);
	end.tv_sec += o->watch_s;
	for (;;) {
		clock_gettime(CLOCK_MONOTONIC, &now);
		if (now.tv_sec > end.tv_sec ||
		    (now.tv_sec == end.tv_sec && now.tv_nsec >= end.tv_nsec))
			break;
		left_ms = (uint32_t)((end.tv_sec - now.tv_sec) * 1000 +
		    (end.tv_nsec - now.tv_nsec) / 1000000);
		if (gt911_qnx_wait(q, left_ms + 1, &ev) != 0)
			break;
		if (ev != GT911_QNX_EV_INT)
			continue;
		error = gt911_read_report(&dev, &rep);
		if (error != 0)
			printf("report: %s\n", strerror(error));
		else if (rep.ready) {
			print_report(&rep);
			reports++;
		}
	}
	gt911_get_counters(&dev, &cnt);
	check(reports > 0, "reports: %u", reports);
	check(cnt.xfer_errors == 0 && cnt.bad_frames == 0,
	    "failed transfers: %u, bad reports: %u", cnt.xfer_errors,
	    cnt.bad_frames);
out:
	gt911_qnx_destroy(q);
	return (0);
}

static const struct {
	const char *name;
	int (*fn)(const struct opts *);
	const char *help;
} cmds[] = {
	{ "info", cmd_info, "show what the I2C driver reports" },
	{ "nack", cmd_nack, "nothing at the address: transfers fail with EIO" },
	{ "gpio", cmd_gpio, "RESET pin wired to INT pin: edges arrive" },
	{ "events", cmd_events, "the driver's timer and stop events arrive" },
	{ "id", cmd_id, "panel wired: reset the GT911 and read its ID" },
	{ "config", cmd_config, "panel wired: print the configuration" },
	{ "watch", cmd_watch, "panel wired: print touch reports" },
};
#define NCMDS (sizeof(cmds) / sizeof(cmds[0]))

static _Noreturn void
usage(void)
{
	size_t i;

	fprintf(stderr,
	    "gt911-check %s\n"
	    "usage: gt911-check [options] command\n"
	    "  -d, --i2c path   I2C device (default " DEFAULT_I2C ")\n"
	    "  -a, --addr addr  GT911 address, 0x5d or 0x14 (default 0x%02x)\n"
	    "  -i, --int gpio   INT pin (default %u)\n"
	    "  -r, --rst gpio   RESET pin (default %u)\n"
	    "  -t, --time s     how long watch runs (default %u)\n"
	    "commands:\n",
	    GT911_VERSION, GT911_ADDR_LOW, DEFAULT_INT_PIN, DEFAULT_RST_PIN,
	    DEFAULT_WATCH_S);
	for (i = 0; i < NCMDS; i++)
		fprintf(stderr, "  %-7s  %s\n", cmds[i].name, cmds[i].help);
	exit(2);
}

static unsigned long
number(const char *s, unsigned long max)
{
	unsigned long v;
	char *end;

	errno = 0;
	v = strtoul(s, &end, 0);
	if (errno != 0 || end == s || *end != '\0' || v > max)
		usage();
	return (v);
}

int
main(int argc, char **argv)
{
	static const struct option longopts[] = {
		{ "i2c", required_argument, NULL, 'd' },
		{ "addr", required_argument, NULL, 'a' },
		{ "int", required_argument, NULL, 'i' },
		{ "rst", required_argument, NULL, 'r' },
		{ "time", required_argument, NULL, 't' },
		{ NULL, 0, NULL, 0 },
	};
	struct opts o;
	size_t i;
	int c;

	o.i2c = DEFAULT_I2C;
	o.addr = GT911_ADDR_LOW;
	o.int_pin = DEFAULT_INT_PIN;
	o.rst_pin = DEFAULT_RST_PIN;
	o.watch_s = DEFAULT_WATCH_S;
	while ((c = getopt_long(argc, argv, OPTSTRING, longopts, NULL)) != -1) {
		switch (c) {
		case 'd':
			o.i2c = optarg;
			break;
		case 'a':
			o.addr = (unsigned int)number(optarg, 0x7f);
			if (o.addr != GT911_ADDR_LOW &&
			    o.addr != GT911_ADDR_HIGH)
				usage();
			break;
		case 'i':
			o.int_pin = (unsigned int)number(optarg, UINT32_MAX);
			break;
		case 'r':
			o.rst_pin = (unsigned int)number(optarg, UINT32_MAX);
			break;
		case 't':
			o.watch_s = (unsigned int)number(optarg, 3600);
			break;
		default:
			usage();
		}
	}
	if (optind != argc - 1)
		usage();

	setvbuf(stdout, NULL, _IOLBF, 0);
	for (i = 0; i < NCMDS; i++) {
		if (strcmp(argv[optind], cmds[i].name) == 0) {
			cmds[i].fn(&o);
			return (failures == 0 ? 0 : 1);
		}
	}
	usage();
}
