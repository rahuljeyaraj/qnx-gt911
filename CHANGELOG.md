<!--
SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
SPDX-License-Identifier: Apache-2.0
-->

# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- Build system and an mtouch plug-in.
- GT911 protocol layer: reset with I2C address selection, chip
  identification, configuration check and optional update, coordinate
  reports and the ESD check.
- Contact tracking: stable contact IDs, releases, and swapped or
  inverted axes.
- A simulated GT911 and a scenario player for the host tests.
- QNX platform layer: I2C through the QNX I2C framework, the INT and
  RESET pins and INT events through rpi_gpio.
- `gt911-check`, a tool for the Raspberry Pi 4 that checks the I2C bus
  and the INT and RESET pins and reads the GT911.
- The plug-in starts the GT911, reads a touch report on each INT edge
  and passes the touches to mtouch, so Screen applications get touch
  events. Faults are logged at a limited rate and counted.
- A build with the simulated GT911 inside the plug-in (`make SIM=1`,
  option `backend=sim`): scenario files and a control file give mtouch
  and Screen touches and faults without a touch panel.
- Recovery: the driver lifts every finger and sets the chip up again
  when the panel stops answering or is unplugged, when the chip
  re-initialises itself, when SDA is held low and when INT storms;
  it reads the reports on a timer while INT edges do not arrive. A
  panel that is not there at start-up does not stop the driver: it
  starts once the panel answers. State changes and counters are
  logged.
- Documentation: configuration and options (`docs/usage.md`), tests
  (`docs/testing.md`), the layers and the state machine
  (`docs/architecture.md`), and running the driver under plms.
- Running the driver as a service: examples for plms and for starting
  it at boot (`config/plms.conf.example`,
  `config/start-touch.sh.example`), and documentation on the user
  mtouch runs as and on running next to other drivers that use
  rpi_gpio.

[unreleased]: https://github.com/rahuljeyaraj/qnx-gt911/commits/main
