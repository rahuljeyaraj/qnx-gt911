<!--
SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
SPDX-License-Identifier: Apache-2.0
-->

# qnx-gt911

A touch screen driver for QNX 8.0. It reads the Goodix GT911 touch
controller over I2C and plugs into QNX's `mtouch` service as the plug-in
`libmtouch-gt911.so`, so Screen applications get multi-touch events from
it like from any other QNX touch driver. It takes the chip's INT pulses
through QNX's `rpi_gpio` resource manager, keeps one contact ID per
finger from touch to release, corrects rotated or mirrored panels, and
recovers by itself when the panel is unplugged, stops answering or
re-initialises itself. A build with a simulated GT911 inside the plug-in
runs mtouch and Screen without a touch panel. The target board is the
Raspberry Pi 4 Model B.

## Status

0.1.0 is the first release. The driver is tested on the build machine
against a simulated GT911. On the Raspberry Pi 4 it has run in mtouch
with Screen, both with that simulated GT911 built in (`SIM=1`) and with
a real 7" touch glass. On the glass it tracks five fingers, and taps and
drags reach a Screen application. Recovery from faults and running under
`plms` have been checked with the simulated GT911 only.

The versions follow [Semantic Versioning](https://semver.org/). What
they cover: the plug-in's name (`driver = gt911`), its options in
`mtouch.conf`, the scenario and control file format of the simulator
build, the commands and options of `gt911-check`, and the supported
SDP and board. Until 1.0 these may still change between minor versions;
[CHANGELOG.md](CHANGELOG.md) says what changed.

## Supported hardware

| Part | Supported |
|---|---|
| Board | Raspberry Pi 4 Model B, I2C1 and two GPIO pins (INT and RESET) |
| OS | QNX Software Development Platform (SDP) 8.0 with Screen and mtouch |
| Touch controller | Goodix GT911 on I2C, at address 0x5d or 0x14 |
| Touch panel | 7" capacitive touch glass with a GT911, such as the DWIN TPC070T0050G01V1 |

Tested with: QNX SDP 8.0 and the QNX SDP 8.0 Quick Start Target Image
for the Raspberry Pi 4, on a Raspberry Pi 4 Model B, with the simulated
GT911 and with a DWIN TPC070T0050G01V1 touch glass. Wiring:
[docs/hardware-setup.md](docs/hardware-setup.md).

## Quick start

Build as in [docs/build.md](docs/build.md). To try the driver without a
panel, build it with the simulated GT911 (`make SIM=1 …`) and copy
`build/aarch64le-sim/libmtouch-gt911.so` and
[config/sim.script.example](config/sim.script.example) (as `sim.script`)
to one directory on the Pi, with this `mtouch.conf`:

```
begin mtouch
  driver = gt911
  display = 1
  options = backend=sim,sim_script=<dir>/sim.script
end mtouch
```

Run mtouch in debug mode next to the system's own mtouch, as a user in
the `i2c` and `gpio` groups:

```sh
cd <dir>
LD_LIBRARY_PATH=$PWD:$LD_LIBRARY_PATH mtouch -d -v -c $PWD/mtouch.conf &
slog2info | grep -e gt911 -e inject
```

```
gt911[INFO]: GT911 fw 1060 at 0x5d on the simulator, 800x480, 5 points, INT falling, driver 0.1.0
```

followed by `inject seqid … x … y …` lines for the scenario's taps,
drags and two-finger moves. Stop that mtouch with `kill <pid>`.

With a panel, wire it as in
[docs/hardware-setup.md](docs/hardware-setup.md), use the normal build
(`build/aarch64le/libmtouch-gt911.so`) and the section in
[config/mtouch.conf.example](config/mtouch.conf.example), and check the
wiring first with `gt911-check id`. For Screen applications to get the
touches, the driver's mtouch replaces the system's one
([docs/usage.md](docs/usage.md#instead-of-the-systems-mtouch)).

## Building

See [docs/build.md](docs/build.md). You need your own QNX SDP 8.0
installation and a checkout of QNX's
[rpi-gpio](https://gitlab.com/qnx/projects/rpi-gpio) project for its
header: this repository contains no QNX SDP files, and releases are
source only. `make check` runs the host tests, which need no SDP.

## Usage

[docs/usage.md](docs/usage.md) describes the `mtouch.conf` section, the
driver options, mapping touches to the display, running the driver
instead of the system's mtouch, under `plms`, as a non-root user, from
boot and next to other GPIO drivers, what the driver logs, recovery,
and the simulator build. The other documents:

- [docs/hardware-setup.md](docs/hardware-setup.md): wiring, what the Pi
  must run, a self-test with one jumper wire and the check tool
  `gt911-check`.
- [docs/architecture.md](docs/architecture.md): the layers, the event
  thread, the states and how faults are handled.
- [docs/porting.md](docs/porting.md): which code comes from Zephyr and
  what was changed.
- [docs/testing.md](docs/testing.md): the host tests and the checks on
  the Pi, each with what passes.

## Known limitations

- The driver has run with one touch glass. Recovery, for example from an
  unplugged panel, has been checked against the simulated GT911 only.
- Some details the GT911 programming guide leaves open are the simulated
  chip's own choice (marked "Not in the PG" in
  [sim/gt911_sim.h](sim/gt911_sim.h) and
  [sim/gt911_sim.c](sim/gt911_sim.c)).
- GT911 only: the driver does not start on another Goodix chip.
- One GT911 per mtouch section.
- The Raspberry Pi 4 Model B is the only board it has run on: the INT
  and RESET pins go through the Pi's `rpi_gpio` resource manager.
- No touch keys, gestures, sleep mode or palm rejection.
- Building needs a local checkout of QNX's rpi-gpio project for
  `sys/rpi_gpio.h`.
- On the Raspberry Pi 4 Quick Start Target Image the system's mtouch
  starts before `rpi_gpio`, so the driver cannot run in it: the
  driver's mtouch has to replace it
  ([docs/usage.md](docs/usage.md#starting-at-boot)).
- mtouch has to start as root to serve Screen; `-U` then switches it to
  another user ([docs/usage.md](docs/usage.md#which-user-mtouch-runs-as)).
- When the driver does not start (a bad option, another chip), mtouch
  goes on running without it, so `plms` does not start it again. Check
  the log after starting mtouch.
- The driver lifts the fingers that are down when mtouch unloads it. If
  mtouch ends without unloading the driver, for example when it
  crashes, a finger that was down then can stay down in Screen until
  the next touch on the same contact ID, and the INT and RESET pins
  stay as the driver set them.

## Licence and provenance

Apache License 2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE). Every
file states its copyright and licence in SPDX form or in
[REUSE.toml](REUSE.toml), checked with [REUSE](https://reuse.software/).

The GT911 protocol layer, [src/gt911.c](src/gt911.c), is ported from
Zephyr's `drivers/input/input_gt911.c` at commit `c4647e2491ff`
(Apache-2.0) and keeps its copyright lines.
[docs/porting.md](docs/porting.md) says what was kept and what was
changed. Everything else is our own: the plug-in, the QNX platform
layer, the contact tracking, the state machine and the driver core,
the check tool and the tests. The simulated GT911 in `sim/` is written
from the GT911 programming guide and datasheet only, not from any
driver's code. No code comes from GPL drivers for this chip, and no
text, tables or figures come from Goodix documents.

## Contributing

Bug reports, questions and patches are welcome. Read
[CONTRIBUTING.md](CONTRIBUTING.md) first. Report security problems
privately as described in [SECURITY.md](SECURITY.md). Everyone taking
part follows the [Code of Conduct](CODE_OF_CONDUCT.md).
