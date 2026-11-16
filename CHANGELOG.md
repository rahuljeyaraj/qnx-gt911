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

- Build system and an empty mtouch plug-in.
- GT911 protocol layer: reset with I2C address selection, chip
  identification, configuration check and optional update, coordinate
  reports and the ESD check. The plug-in does not use it yet.
- Contact tracking: stable contact IDs, releases, and swapped or
  inverted axes.
- A simulated GT911 and a scenario player for the host tests.
- QNX platform layer: I2C through the QNX I2C framework, the INT and
  RESET pins and INT events through rpi_gpio. The plug-in does not use
  it yet.
- `gt911-check`, a tool for the Raspberry Pi 4 that checks the I2C bus
  and the INT and RESET pins and reads the GT911.

[unreleased]: https://github.com/rahuljeyaraj/qnx-gt911/commits/main
