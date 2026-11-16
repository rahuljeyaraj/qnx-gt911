<!--
SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
SPDX-License-Identifier: Apache-2.0
-->

# qnx-gt911

A touch screen driver for QNX 8.0. It reads the Goodix GT911 touch
controller over I2C and plugs into QNX's `mtouch` service as the plug-in
`libmtouch-gt911.so`, so Screen applications get multi-touch events from
it like from any other QNX touch driver. The first target board is the
Raspberry Pi 4 Model B.

## Status

Early development. The driver runs in mtouch on the Raspberry Pi 4 with
a simulated GT911; it has not been tested with a touch panel yet.
Options, file names and the source layout will change without notice
until the first release.

## Planned supported hardware

| Part | Planned support |
|---|---|
| Board | Raspberry Pi 4 Model B |
| OS | QNX Software Development Platform (SDP) 8.0 with Screen and mtouch |
| Touch controller | Goodix GT911 on I2C |
| Touch panel | DWIN 7" capacitive touch glass with GT911 (TPC070T0050G01V1) |

Nothing in this table is tested yet. The table will list the SDP version
and BSP build each release was tested with.

## Building

See [docs/build.md](docs/build.md). You need your own QNX SDP 8.0
installation: this repository contains no QNX SDP files, and releases are
source only.

## Using and testing

[docs/usage.md](docs/usage.md) describes the `mtouch.conf` section, the
driver options, recovery, running as a service under plms (as a
non-root user, from boot, next to other GPIO drivers) and the build
with a simulated GT911. [docs/testing.md](docs/testing.md) lists the
tests and what passes. [docs/architecture.md](docs/architecture.md)
shows how the driver is built.
[docs/hardware-setup.md](docs/hardware-setup.md) shows the wiring.

## Licence

Apache License 2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE). Every
file states its copyright and licence in SPDX form, checked with
[REUSE](https://reuse.software/).

## Contributing

Bug reports, questions and patches are welcome. Read
[CONTRIBUTING.md](CONTRIBUTING.md) first. Report security problems
privately as described in [SECURITY.md](SECURITY.md). Everyone taking
part follows the [Code of Conduct](CODE_OF_CONDUCT.md).
