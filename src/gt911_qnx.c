/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * QNX platform layer. See gt911_qnx.h for what each function does and
 * which thread calls it.
 *
 * The I2C bus is a client connection to a QNX I2C master driver
 * (DCMD_I2C_* in <hw/i2c.h>). The pins belong to the rpi_gpio resource
 * manager (gitlab.com/qnx/projects/rpi-gpio), which takes _IO_MSG
 * messages on /dev/gpio/msg and reports pin events as pulses. Its header,
 * <sys/rpi_gpio.h>, is not part of the QNX SDP; the Makefile takes its
 * directory in RPI_GPIO_INC.
 */

#include <sys/neutrino.h>
#include <sys/rpi_gpio.h>

#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <hw/i2c.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "gt911.h"
#include "gt911_qnx.h"

#define GT911_QNX_GPIO_PATH "/dev/gpio/msg"

/* How often gt911_qnx_wait_path() looks for the path. */
#define GT911_QNX_PATH_POLL_MS 100

/*
 * Waits shorter than this spin. A sleep lasts until the next clock tick
 * at the earliest, which is longer than such a wait needs to be.
 */
#define GT911_QNX_SPIN_MAX_US 100

/* Pulse codes on the private channel. */
enum {
	GT911_QNX_PULSE_INT = _PULSE_CODE_MINAVAIL,
	GT911_QNX_PULSE_TICK,
	GT911_QNX_PULSE_POLL,
	GT911_QNX_PULSE_STOP,
	GT911_QNX_PULSE_SIMTICK,
};

struct gt911_qnx_timer {
	bool created;
	timer_t id;
};

struct gt911_qnx {
	int chid; /* private channel the pulses arrive on */
	int coid; /* our own connection to it */

	int i2c_fd;
	uint32_t i2c_status; /* status bits of the last failed transfer */
	/*
	 * The devctl message: an i2c_send_t or i2c_sendrecv_t header, then
	 * the data. Words, so that the header is aligned.
	 */
	uint32_t i2c_msg[(sizeof(i2c_sendrecv_t) + GT911_QNX_XFER_MAX + 3) / 4];

	int gpio_fd;
	unsigned int int_gpio;
	unsigned int rst_gpio;
	unsigned int int_func; /* pin functions before gpio_open */
	unsigned int rst_func;
	bool int_out;		/* INT is an output now */
	struct sigevent int_ev; /* registered with the kernel for rpi_gpio */

	struct gt911_qnx_timer tick;
	struct gt911_qnx_timer poll;
	struct gt911_qnx_timer simtick;
};

static int gt911_qnx_xfer(void *arg, uint8_t addr, const uint8_t *w,
    size_t wlen, uint8_t *r, size_t rlen);
static int gt911_qnx_int_pin(void *arg, enum gt911_pin state);
static int gt911_qnx_rst_pin(void *arg, bool assert);
static void gt911_qnx_delay_us(void *arg, uint32_t us);

const struct gt911_bus_ops gt911_qnx_bus_ops = {
	.xfer = gt911_qnx_xfer,
	.int_pin = gt911_qnx_int_pin,
	.rst_pin = gt911_qnx_rst_pin,
	.delay_us = gt911_qnx_delay_us,
};

static uint64_t
gt911_qnx_now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec);
}

static void
gt911_qnx_sleep_us(uint32_t us)
{
	struct timespec ts;

	ts.tv_sec = us / 1000000u;
	ts.tv_nsec = (long)(us % 1000000u) * 1000;
	while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
		;
}

int
gt911_qnx_wait_path(const char *path, uint32_t timeout_ms)
{
	uint64_t deadline;

	deadline = gt911_qnx_now_ns() + (uint64_t)timeout_ms * 1000000u;
	for (;;) {
		if (access(path, F_OK) == 0)
			return (0);
		if (gt911_qnx_now_ns() >= deadline)
			return (ETIMEDOUT);
		gt911_qnx_sleep_us(GT911_QNX_PATH_POLL_MS * 1000u);
	}
}

int
gt911_qnx_create(struct gt911_qnx **qp)
{
	struct gt911_qnx *q;
	int error;

	q = calloc(1, sizeof(*q));
	if (q == NULL)
		return (ENOMEM);
	q->i2c_fd = -1;
	q->gpio_fd = -1;

	q->chid = ChannelCreate(_NTO_CHF_PRIVATE);
	if (q->chid == -1) {
		error = errno;
		goto out_free;
	}
	q->coid = ConnectAttach(0, 0, q->chid, _NTO_SIDE_CHANNEL, 0);
	if (q->coid == -1) {
		error = errno;
		goto out_channel;
	}
	*qp = q;
	return (0);

out_channel:
	ChannelDestroy(q->chid);
out_free:
	free(q);
	return (error);
}

static int
gt911_qnx_gpio_msg(int fd, unsigned int subtype, unsigned int gpio,
    unsigned int value, unsigned int *reply)
{
	rpi_gpio_msg_t m;

	memset(&m, 0, sizeof(m));
	m.hdr.type = _IO_MSG;
	m.hdr.mgrid = RPI_GPIO_IOMGR;
	m.hdr.subtype = subtype;
	m.gpio = gpio;
	m.value = value;
	if (MsgSend(fd, &m, sizeof(m), &m, sizeof(m)) == -1)
		return (errno);
	if (reply != NULL)
		*reply = m.value;
	return (0);
}

static void
gt911_qnx_gpio_close(struct gt911_qnx *q)
{
	/*
	 * RESET first: its function at boot holds the chip in reset, so the
	 * chip lets go of INT before INT gets its old function back.
	 * Closing the connection makes rpi_gpio drop the INT event.
	 */
	(void)gt911_qnx_gpio_msg(q->gpio_fd, RPI_GPIO_SET_SELECT, q->rst_gpio,
	    q->rst_func, NULL);
	(void)gt911_qnx_gpio_msg(q->gpio_fd, RPI_GPIO_SET_SELECT, q->int_gpio,
	    q->int_func, NULL);
	(void)MsgUnregisterEvent(&q->int_ev);
	close(q->gpio_fd);
	q->gpio_fd = -1;
}

static void
gt911_qnx_timer_delete(struct gt911_qnx_timer *t)
{
	if (t->created)
		timer_delete(t->id);
	t->created = false;
}

void
gt911_qnx_destroy(struct gt911_qnx *q)
{
	if (q == NULL)
		return;
	gt911_qnx_timer_delete(&q->tick);
	gt911_qnx_timer_delete(&q->poll);
	gt911_qnx_timer_delete(&q->simtick);
	if (q->gpio_fd != -1)
		gt911_qnx_gpio_close(q);
	if (q->i2c_fd != -1)
		close(q->i2c_fd);
	ConnectDetach(q->coid);
	ChannelDestroy(q->chid);
	free(q);
}

int
gt911_qnx_i2c_open(struct gt911_qnx *q, const char *path)
{
	if (q->i2c_fd != -1)
		return (EINVAL);
	q->i2c_fd = open(path, O_RDWR);
	if (q->i2c_fd == -1)
		return (errno);
	q->i2c_status = 0;
	return (0);
}

int
gt911_qnx_i2c_info(struct gt911_qnx *q, struct gt911_qnx_i2c_info *info)
{
	i2c_driver_info_t di;
	int error;

	if (q->i2c_fd == -1)
		return (ENXIO);
	memset(&di, 0, sizeof(di));
	error = devctl(q->i2c_fd, DCMD_I2C_DRIVER_INFO, &di, sizeof(di), NULL);
	if (error != EOK)
		return (error);
	info->speed_mode = di.speed_mode;
	info->addr_mode = di.addr_mode;
	info->verbosity = di.verbosity;
	info->caps = di.caps;
	return (0);
}

uint32_t
gt911_qnx_i2c_status(const struct gt911_qnx *q)
{
	return (q->i2c_status);
}

int
gt911_qnx_i2c_bus_reset(struct gt911_qnx *q)
{
	if (q->i2c_fd == -1)
		return (ENXIO);
	return (devctl(q->i2c_fd, DCMD_I2C_BUS_RESET, NULL, 0, NULL));
}

/* Keeps the driver's account of a failed transfer for the caller. */
static void
gt911_qnx_i2c_failed(struct gt911_qnx *q)
{
	i2c_status_t st;

	st = 0;
	if (devctl(q->i2c_fd, DCMD_I2C_STATUS, &st, sizeof(st), NULL) != EOK)
		st = 0;
	q->i2c_status = (uint32_t)st;
}

/*
 * A write is one DCMD_I2C_SEND. A read is one DCMD_I2C_SENDRECV: the
 * register address, a repeated start and the read (PG 2.2). Both end
 * with a stop. The driver sends the data after the header and puts what
 * it received in the same place.
 */
static int
gt911_qnx_xfer(void *arg, uint8_t addr, const uint8_t *w, size_t wlen,
    uint8_t *r, size_t rlen)
{
	struct gt911_qnx *q = arg;
	i2c_sendrecv_t *sr;
	i2c_send_t *s;
	int error;

	if (q->i2c_fd == -1)
		return (ENXIO);
	if (wlen == 0 || wlen > GT911_QNX_XFER_MAX || rlen > GT911_QNX_XFER_MAX)
		return (EINVAL);

	if (rlen == 0) {
		s = (i2c_send_t *)q->i2c_msg;
		s->slave.addr = addr;
		s->slave.fmt = I2C_ADDRFMT_7BIT;
		s->len = (uint32_t)wlen;
		s->stop = 1;
		memcpy(s + 1, w, wlen);
		error = devctl(q->i2c_fd, DCMD_I2C_SEND, s, sizeof(*s) + wlen,
		    NULL);
	} else {
		sr = (i2c_sendrecv_t *)q->i2c_msg;
		sr->slave.addr = addr;
		sr->slave.fmt = I2C_ADDRFMT_7BIT;
		sr->send_len = (uint32_t)wlen;
		sr->recv_len = (uint32_t)rlen;
		sr->stop = 1;
		memcpy(sr + 1, w, wlen);
		error = devctl(q->i2c_fd, DCMD_I2C_SENDRECV, sr,
		    sizeof(*sr) + (wlen > rlen ? wlen : rlen), NULL);
		if (error == EOK)
			memcpy(r, sr + 1, rlen);
	}
	if (error != EOK) {
		gt911_qnx_i2c_failed(q);
		return (error);
	}
	return (0);
}

static void
gt911_qnx_delay_us(void *arg, uint32_t us)
{
	(void)arg;
	if (us < GT911_QNX_SPIN_MAX_US)
		(void)nanospin_ns(us * 1000ul);
	else
		gt911_qnx_sleep_us(us);
}

/*
 * rpi_gpio sets the level of an output only, so a pin that becomes an
 * output drives the level last written for it until the write that
 * follows. INT is only driven while RESET is asserted or just released,
 * as part of the address selection (PG 4.2), which gt911_reset() starts
 * with RESET asserted.
 */
static int
gt911_qnx_int_pin(void *arg, enum gt911_pin state)
{
	struct gt911_qnx *q = arg;
	int error;

	if (q->gpio_fd == -1)
		return (ENXIO);
	if (state == GT911_PIN_INPUT) {
		error = gt911_qnx_gpio_msg(q->gpio_fd, RPI_GPIO_SET_SELECT,
		    q->int_gpio, RPI_GPIO_FUNC_IN, NULL);
		if (error == 0)
			q->int_out = false;
		return (error);
	}
	if (!q->int_out) {
		error = gt911_qnx_gpio_msg(q->gpio_fd, RPI_GPIO_SET_SELECT,
		    q->int_gpio, RPI_GPIO_FUNC_OUT, NULL);
		if (error != 0)
			return (error);
		q->int_out = true;
	}
	return (gt911_qnx_gpio_msg(q->gpio_fd, RPI_GPIO_WRITE, q->int_gpio,
	    state == GT911_PIN_HIGH ? 1 : 0, NULL));
}

static int
gt911_qnx_rst_pin(void *arg, bool assert)
{
	struct gt911_qnx *q = arg;

	if (q->gpio_fd == -1)
		return (ENXIO);
	return (gt911_qnx_gpio_msg(q->gpio_fd, RPI_GPIO_WRITE, q->rst_gpio,
	    assert ? 0 : 1, NULL));
}

int
gt911_qnx_gpio_open(struct gt911_qnx *q, unsigned int int_gpio,
    unsigned int rst_gpio)
{
	int error, fd;

	if (q->gpio_fd != -1 || int_gpio >= RPI_GPIO_NUM ||
	    rst_gpio >= RPI_GPIO_NUM || int_gpio == rst_gpio)
		return (EINVAL);

	fd = open(GT911_QNX_GPIO_PATH, O_RDWR);
	if (fd == -1)
		return (errno);

	/*
	 * Holding the chip in reset until gt911_reset() runs keeps it from
	 * starting while INT floats, which leaves its address undefined
	 * (PG 4.2).
	 */
	error = gt911_qnx_gpio_msg(fd, RPI_GPIO_SET_SELECT, rst_gpio,
	    RPI_GPIO_FUNC_OUT, &q->rst_func);
	if (error != 0)
		goto out_close;
	error = gt911_qnx_gpio_msg(fd, RPI_GPIO_WRITE, rst_gpio, 0, NULL);
	if (error != 0)
		goto out_rst_func;

	/*
	 * The GT911 drives INT itself once it runs (PG 1), so the pin
	 * needs no pull; the address selection relies on INT following
	 * the host while the host drives it.
	 */
	error = gt911_qnx_gpio_msg(fd, RPI_GPIO_SET_SELECT, int_gpio,
	    RPI_GPIO_FUNC_IN, &q->int_func);
	if (error != 0)
		goto out_rst_func;
	error = gt911_qnx_gpio_msg(fd, RPI_GPIO_PUD, int_gpio, RPI_GPIO_PUD_OFF,
	    NULL);
	if (error != 0)
		goto out_int_func;

	/*
	 * rpi_gpio delivers the event with MsgDeliverEvent(), which needs it
	 * registered, and stores the pin number and level in its value,
	 * which needs it updateable.
	 */
	SIGEV_PULSE_INIT(&q->int_ev, q->coid, SIGEV_PULSE_PRIO_INHERIT,
	    GT911_QNX_PULSE_INT, 0);
	SIGEV_MAKE_UPDATEABLE(&q->int_ev);
	if (MsgRegisterEvent(&q->int_ev, fd) == -1) {
		error = errno;
		goto out_int_func;
	}

	q->gpio_fd = fd;
	q->int_gpio = int_gpio;
	q->rst_gpio = rst_gpio;
	q->int_out = false;
	return (0);

out_int_func:
	(void)gt911_qnx_gpio_msg(fd, RPI_GPIO_SET_SELECT, int_gpio, q->int_func,
	    NULL);
out_rst_func:
	(void)gt911_qnx_gpio_msg(fd, RPI_GPIO_SET_SELECT, rst_gpio, q->rst_func,
	    NULL);
out_close:
	close(fd);
	return (error);
}

int
gt911_qnx_int_arm(struct gt911_qnx *q, enum gt911_qnx_edge edge)
{
	rpi_gpio_event_t ev;

	if (q->gpio_fd == -1)
		return (ENXIO);
	memset(&ev, 0, sizeof(ev));
	ev.hdr.type = _IO_MSG;
	ev.hdr.mgrid = RPI_GPIO_IOMGR;
	ev.hdr.subtype = RPI_GPIO_ADD_EVENT;
	ev.gpio = q->int_gpio;
	switch (edge) {
	case GT911_QNX_EDGE_NONE:
		/* rpi_gpio keeps the pin for this client, with no event. */
		ev.detect = RPI_EVENT_NONE;
		break;
	case GT911_QNX_EDGE_RISING:
		ev.detect = RPI_EVENT_EDGE_RISING;
		break;
	case GT911_QNX_EDGE_FALLING:
		ev.detect = RPI_EVENT_EDGE_FALLING;
		break;
	default:
		return (EINVAL);
	}
	ev.match = 1;
	ev.event = q->int_ev;
	if (MsgSend(q->gpio_fd, &ev, sizeof(ev), NULL, 0) == -1)
		return (errno);
	return (0);
}

int
gt911_qnx_int_level(struct gt911_qnx *q, bool *high)
{
	unsigned int level;
	int error;

	if (q->gpio_fd == -1)
		return (ENXIO);
	error = gt911_qnx_gpio_msg(q->gpio_fd, RPI_GPIO_READ, q->int_gpio, 0,
	    &level);
	if (error != 0)
		return (error);
	*high = level != 0;
	return (0);
}

/* Creates t on first use, then (re)starts it with period_ms. */
static int
gt911_qnx_timer_start(struct gt911_qnx *q, struct gt911_qnx_timer *t, int code,
    uint32_t period_ms)
{
	struct itimerspec its;
	struct sigevent sev;

	if (period_ms == 0)
		return (EINVAL);
	if (!t->created) {
		SIGEV_PULSE_INIT(&sev, q->coid, SIGEV_PULSE_PRIO_INHERIT, code,
		    0);
		if (timer_create(CLOCK_MONOTONIC, &sev, &t->id) == -1)
			return (errno);
		t->created = true;
	}
	its.it_value.tv_sec = period_ms / 1000u;
	its.it_value.tv_nsec = (long)(period_ms % 1000u) * 1000000;
	its.it_interval = its.it_value;
	if (timer_settime(t->id, 0, &its, NULL) == -1)
		return (errno);
	return (0);
}

int
gt911_qnx_tick_start(struct gt911_qnx *q, uint32_t period_ms)
{
	if (q->tick.created)
		return (EINVAL);
	return (gt911_qnx_timer_start(q, &q->tick, GT911_QNX_PULSE_TICK,
	    period_ms));
}

int
gt911_qnx_simtick_start(struct gt911_qnx *q, uint32_t period_ms)
{
	if (q->simtick.created)
		return (EINVAL);
	return (gt911_qnx_timer_start(q, &q->simtick, GT911_QNX_PULSE_SIMTICK,
	    period_ms));
}

int
gt911_qnx_poll_start(struct gt911_qnx *q, uint32_t period_ms)
{
	return (gt911_qnx_timer_start(q, &q->poll, GT911_QNX_PULSE_POLL,
	    period_ms));
}

int
gt911_qnx_poll_stop(struct gt911_qnx *q)
{
	struct itimerspec its;

	if (!q->poll.created)
		return (0);
	memset(&its, 0, sizeof(its));
	if (timer_settime(q->poll.id, 0, &its, NULL) == -1)
		return (errno);
	return (0);
}

int
gt911_qnx_wait(struct gt911_qnx *q, uint32_t timeout_ms,
    enum gt911_qnx_event *ev)
{
	struct _pulse p;
	uint64_t deadline, left, now;

	deadline = gt911_qnx_now_ns() + (uint64_t)timeout_ms * 1000000u;
	for (;;) {
		if (timeout_ms != 0) {
			now = gt911_qnx_now_ns();
			if (now >= deadline)
				return (ETIMEDOUT);
			left = deadline - now;
			TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE,
			    NULL, &left, NULL);
		}
		if (MsgReceivePulse(q->chid, &p, sizeof(p), NULL) == -1) {
			if (errno == EINTR)
				continue;
			return (errno);
		}
		switch (p.code) {
		case GT911_QNX_PULSE_INT:
			*ev = GT911_QNX_EV_INT;
			return (0);
		case GT911_QNX_PULSE_TICK:
			*ev = GT911_QNX_EV_TICK;
			return (0);
		case GT911_QNX_PULSE_POLL:
			*ev = GT911_QNX_EV_POLL;
			return (0);
		case GT911_QNX_PULSE_STOP:
			*ev = GT911_QNX_EV_STOP;
			return (0);
		case GT911_QNX_PULSE_SIMTICK:
			*ev = GT911_QNX_EV_SIMTICK;
			return (0);
		default:
			/* Not ours: the kernel's own pulses have codes < 0. */
			continue;
		}
	}
}

int
gt911_qnx_send(struct gt911_qnx *q, enum gt911_qnx_event ev)
{
	int code;

	switch (ev) {
	case GT911_QNX_EV_INT:
		code = GT911_QNX_PULSE_INT;
		break;
	case GT911_QNX_EV_TICK:
		code = GT911_QNX_PULSE_TICK;
		break;
	case GT911_QNX_EV_POLL:
		code = GT911_QNX_PULSE_POLL;
		break;
	case GT911_QNX_EV_STOP:
		code = GT911_QNX_PULSE_STOP;
		break;
	case GT911_QNX_EV_SIMTICK:
		code = GT911_QNX_PULSE_SIMTICK;
		break;
	default:
		return (EINVAL);
	}
	if (MsgSendPulse(q->coid, -1, code, 0) == -1)
		return (errno);
	return (0);
}
