<!--
SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
SPDX-License-Identifier: Apache-2.0
-->

# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.1.0] - 2026-12-12

The first release.

### Added

- `libmtouch-gt911.so`, an mtouch plug-in for one Goodix GT911 touch
  controller on I2C (`driver = gt911` in `mtouch.conf`), with its INT
  and RESET pins through `rpi_gpio` on the Raspberry Pi 4. Screen
  applications get its touches as multi-touch events.
- Start-up with the chip's I2C address selected during the reset
  (`0x5d` or `0x14`), the other address tried if the chip does not
  answer, and the chip's size and number of points taken from its own
  configuration.
- Up to five fingers, each with one contact ID from touch to release,
  and `swap_xy`, `invert_x` and `invert_y` for panels mounted rotated or
  mirrored.
- The chip's configuration is never changed unless `cfg_write=1` is
  set; then the driver writes `x_max`, `y_max`, `max_touch` and
  `int_mode` only when they differ from the chip's.
- Recovery without help: the driver lifts every finger and sets the
  chip up again when the panel stops answering or is unplugged, when
  the chip re-initialises itself (ESD check), when SDA is held low and
  when INT pulses storm; it reads the reports on a timer while INT
  pulses do not arrive; and it starts once the panel answers when the
  panel is not there at start-up. Each change of state is logged with
  its reason and the fault counters.
- A build with a simulated GT911 inside the plug-in (`make SIM=1`,
  option `backend=sim`): scenario files and a control file give mtouch
  and Screen touches and faults without a touch panel.
- `gt911-check`, a tool for the Raspberry Pi 4 that checks the I2C bus,
  the INT and RESET pins (with one jumper wire) and reads the GT911's
  ID, configuration and reports.
- Examples for running the driver under `plms`, as a non-root user and
  from boot (`config/plms.conf.example`,
  `config/start-touch.sh.example`), and an `mtouch.conf` example with
  every option.
- The GT911 protocol layer ported from Zephyr's `input_gt911.c`
  (Apache-2.0).
- Host tests of the protocol layer, the contact tracking, the state
  machine and the driver core against a simulated GT911 (`make check`),
  and documents on building, wiring, usage, the architecture, the port
  and testing in `docs/`.
- `config/secpol.txt.example`, the rules for an mtouch with this driver in
  a QNX security policy, and how to start it with its type.

[unreleased]: https://github.com/rahuljeyaraj/qnx-gt911/compare/v0.1.0...HEAD
[0.1.0]: https://github.com/rahuljeyaraj/qnx-gt911/releases/tag/v0.1.0
