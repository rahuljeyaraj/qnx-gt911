<!--
SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
SPDX-License-Identifier: Apache-2.0
-->

# Architecture

How the driver is built: its layers, its one thread and the path of a
touch, and the state machine that recovers from faults.

## Layers

```
 Screen application
     ^  SCREEN_EVENT_MTOUCH_TOUCH, _MOVE, _RELEASE
 Screen
     ^
 mtouch (QNX touch service): reads mtouch.conf, loads libmtouch-gt911.so
     |  mtouch_driver_init(options), mtouch_driver_fini()
     v
 +--------------------------------------------------------------------+
 | src/gt911_mtouch.c   plug-in glue: options, mtouch callbacks,       |
 |                      the event thread, the simulator files          |
 +--------------------------------------------------------------------+
 | src/gt911_core.c     driver core: start, report reads, ESD check,   |
 |                      carries out the state machine's actions        |
 | src/gt911_state.c    state machine: decisions only                  |
 | src/gt911_contacts.c track IDs to contact slots, releases,          |
 |                      swap and invert                                |
 +--------------------------------------------------------------------+
 | src/gt911.c          GT911 protocol: reset and address select,      |
 | src/gt911_report.c   probe, configuration, reports, ESD check       |
 +------------------ struct gt911_bus_ops ----------------------------+
 | src/gt911_qnx.c      QNX platform  | src/gt911_simdev.c + sim/       |
 |  I2C devctls, rpi_gpio pins,       |  the simulated GT911            |
 |  INT events, timers                |  (host tests, SIM=1 build)      |
 +------------------------------------+---------------------------------+
```

- Everything between the glue and the bus operations is plain C99 with
  no QNX headers. The host tests build it with gcc and run it against
  the simulated GT911, the driver core included: the tests drive it the
  way the event thread does.
- Only `gt911_mtouch.c` includes the mtouch headers (`input/`). Only it
  and `gt911_qnx.c` include QNX OS headers.
- The core reaches mtouch, the INT event, the poll timer and the log
  through a set of hooks (`struct gt911_core_hooks`), and the chip
  through `struct gt911_bus_ops`.
- The simulated GT911 in `sim/` is written from the GT911 programming
  guide and datasheet, not from the driver, so a driver that misreads
  the guide fails a test.

## The thread and the path of a touch

mtouch's own thread runs `mtouch_driver_init()` and
`mtouch_driver_fini()`. In between, one event thread owns the chip and
handles one event at a time:

| Event | From | What the thread does |
|---|---|---|
| INT | an INT edge, as a pulse from rpi_gpio | reads one report |
| TICK | a timer, every second | ESD check; looks for a report INT did not announce; in RECOVERY, retries the chip |
| POLL | a timer, only in POLL | reads one report |
| STOP | fini | lifts every finger still down, ends |

The path of one touch:

```
GT911 INT edge -> GPIO interrupt -> rpi_gpio -> pulse on the driver's channel
  -> event thread -> I2C read of the status and every point in one transfer
  -> status cleared -> contact slots -> mtouch_driver_process_packet()
  -> mtouch callbacks -> Screen
```

The status is cleared only after a good read. While it is set, the chip
keeps its report and signals it again (GT911 programming guide,
section 5), so a failed read loses nothing. Every packet holds every
slot, so a finger that lifts gives exactly one release.

## States

| State | Meaning | Reports read | Leaves for |
|---|---|---|---|
| `INIT` | before the start and after the stop | no | `RUN` when the chip starts; `RECOVERY` when it does not answer |
| `RUN` | INT pulses announce the reports | on INT | `RECOVERY`, `REINIT`, `POLL` |
| `POLL` | INT pulses are missed | on a poll timer | `RUN` at the first INT pulse; `RECOVERY`, `REINIT` |
| `REINIT` | the chip re-initialised itself | no | `RUN` once it is set up again; `RECOVERY` if that fails |
| `RECOVERY` | the chip does not answer or misbehaves | no | `RUN` once a retry sets it up again |

Every change from `RUN` or `POLL` to another state lifts the fingers
that are down first, so no finger stays down in Screen while the
driver reads no reports. Each change of state is logged with its
reason, followed by the counters.

## Faults

| Fault | How the driver sees it | What it does |
|---|---|---|
| An I2C transfer fails | the I2C driver's error | counts it; the chip signals the same report again. Three failures in a row: `RECOVERY` |
| The panel is unplugged | transfers fail; with no finger down, the tick's ESD check fails | the ESD check is tried again at once; three failures: `RECOVERY` |
| The chip re-initialises itself, as after an electrostatic discharge | the tick reads 0 from ESD_Check (programming guide, section 3.1) | `REINIT`: probe, configuration if allowed, ESD check and INT armed again; no reset |
| INT edges do not arrive | a tick finds a report waiting with no INT pulse since the tick before; three times with no INT pulse at all | `POLL`; the first INT pulse ends it |
| INT pulses with no report (INT storm) | more than 50 INT pulses in one tick find no report | `RECOVERY` |
| SDA held low | every transfer fails | `RECOVERY`; the chip's reset frees the bus |
| A report with too many points | the point count | dropped and counted; no finger moves or lifts |
| The chip does not answer at start-up | no answer at either address | the driver starts anyway in `RECOVERY`, with the size from the `width` and `height` options or 800x480, and tells mtouch the chip's size once it answers |
| Another chip, or no size known | product ID, configuration | the driver does not start |

In `RECOVERY`, every tick disarms INT, asks the I2C driver for a bus
reset (some refuse; that is not an error), resets the chip with the
address select sequence, probes it, writes the configuration if
`cfg_write=1` asks for it, arms the ESD check and arms INT again. The
first failed retry is logged; the others are not, until the chip is
back.

The configuration is written only when a field differs from the chip's.
If the chip does not show a block it was sent, or its own block is not
valid, the driver does not write it again until mtouch restarts it:
every write goes to the chip's flash.

## Files

| File | What it holds |
|---|---|
| `src/gt911_mtouch.c` | `mtouch_driver_init()`, `mtouch_driver_fini()`, options, callbacks, event thread |
| `src/gt911_core.c`, `.h` | the driver core and its hooks |
| `src/gt911_state.c`, `.h` | states, events, actions |
| `src/gt911_contacts.c`, `.h` | contact slots and the mounting transform |
| `src/gt911.c`, `.h` | the GT911 protocol (ported from Zephyr's `input_gt911.c`; see [porting.md](porting.md)) |
| `src/gt911_report.c`, `.h` | configuration checksum and report parsing |
| `src/gt911_reg.h` | GT911 registers and fields |
| `src/gt911_qnx.c`, `.h` | QNX I2C, rpi_gpio, pulses and timers |
| `src/gt911_simdev.c`, `.h` | the simulated GT911 as the plug-in's chip (`SIM=1`) |
| `sim/` | the simulated GT911 and its scenario player |
| `tests/` | host tests |
| `tools/gt911-check.c` | the Pi check tool for the I2C bus and the pins |
