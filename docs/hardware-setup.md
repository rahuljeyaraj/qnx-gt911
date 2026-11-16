<!--
SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
SPDX-License-Identifier: Apache-2.0
-->

# Hardware setup

The driver talks to the GT911 over I2C and uses two GPIO pins: RESET to
reset the chip and INT, which the chip pulses when it has a touch
report and which the driver also drives briefly during a reset to pick
the chip's I2C address. This page describes the Raspberry Pi 4 Model B
wiring, a self-test with one jumper wire that checks the Pi side before
the touch panel is connected, and the check tool, `gt911-check`.

## Wiring

The GT911 sits on I2C1, which the QNX I2C driver presents as
`/dev/i2c1`. Touch panels with a GT911 usually bring out six signals on
a flat cable; the pin numbers below are those of such a 6-pin cable,
but check them against your panel's data sheet.

| Signal | Panel cable pin | Pi header pin | GPIO |
|---|---|---|---|
| SCL | 1 | 5 | GPIO3 (SCL1) |
| SDA | 2 | 3 | GPIO2 (SDA1) |
| INT | 3 | 7 | GPIO4 |
| GND | 4 | 9 | |
| VDD 3.3 V | 5 | 17 | |
| RESET (active low) | 6 | 13 | GPIO27 |

Turn the Pi off before changing any wires.

With these pins the driver uses the I2C address 0x5d. GPIO4 is UART3's
transmit pin by default; nothing on the QNX Quick Start Target Image
uses UART3.

The Pi has pull-up resistors on SDA and SCL. Panels often have their
own as well; both together are fine at the bus speed the Pi uses.

### Flat cable to header pins

The panel's flat cable needs an adapter board for a 0.5 mm pitch
connector to reach jumper wires. Do not solder to the cable. Flat cables
with contacts on one side can come out of the adapter in reverse order,
so check before wiring: on many panels the metal stiffener on the end
of the cable is connected to ground. With a continuity tester between
the stiffener and the adapter's pins, a beep on pin 4 (GND in the table
above) means the order is as in the table; a beep on pin 3 means it is
reversed.

## What the Pi must run

- `i2c-bcm2711`, the I2C driver, providing `/dev/i2c1`.
- `rpi_gpio`, the GPIO resource manager from QNX's
  [rpi-gpio](https://gitlab.com/qnx/projects/rpi-gpio) project, providing
  `/dev/gpio/msg`.
- A user in the groups that own those devices (`i2c` and `gpio` on the
  QNX Quick Start Target Image for the Pi 4, where both programs start
  at boot).

The tool and the driver leave the I2C bus speed as the I2C driver was
started, since other devices on the bus share it.

They take GPIO27 as an output, driven low, which holds the GT911 in
reset until the driver resets it with the address selection, and GPIO4
as an input with its pull resistor off. When they finish they put back
the pin functions they found. The pull resistor of GPIO4 stays off.

## Self-test with one jumper wire

Before the panel is connected, one wire on the Pi header checks both
GPIO pins and the event path from the INT pin to the driver:

| Wire | Pins | Checks |
|---|---|---|
| RESET to INT | 13 to 7 | each change on GPIO27 arrives as an event from GPIO4, for rising and for falling edges (`gpio`) |

Copy `build/aarch64le/gt911-check` to the Pi and run, as the user
above:

```sh
gt911-check info
gt911-check nack
gt911-check events
gt911-check gpio
```

Each check prints one line that starts with `pass:` or `FAIL:`. The exit
status is 0 only if every check passed.

`nack` expects nothing to answer at the GT911's address, so run it
before the panel is connected.

Remove the wire before connecting the panel. The commands that reset
the GT911 (`id`, `config`, `watch`) first check that the wire is gone,
because the reset drives the two pins to different levels.

## The check tool

```
gt911-check [-d path] [-a addr] [-i gpio] [-r gpio] [-t s] command
```

| Command | Needs | What it checks |
|---|---|---|
| `info` | | Prints the speed modes, address modes and capabilities the I2C driver reports |
| `nack` | nothing at the address | A read and a write at the GT911's address fail with EIO; prints the status the I2C driver reports and the result of an I2C bus reset, then tries the read and write again |
| `events` | | The timer and stop events the driver's event thread waits for arrive, and the wait for a device path works |
| `gpio` | pins 13 to 7 | Changes GPIO27 ten times each way: with rising edges armed on GPIO4, ten rising-edge events and no others arrive, then the same for falling edges; GPIO4 reads back each level; no events arrive while disarmed |
| `id` | the panel | Resets the GT911 with the address selection and reads its product ID, firmware version and configuration summary |
| `config` | the panel | As `id`, then prints the configuration bytes and checks their checksum |
| `watch` | the panel | As `id`, then prints each touch report the GT911 sends while you touch the panel |

| Option | Default | Meaning |
|---|---|---|
| `-d`, `--i2c` | `/dev/i2c1` | I2C device |
| `-a`, `--addr` | `0x5d` | GT911 address: `0x5d` or `0x14` |
| `-i`, `--int` | `4` | INT GPIO |
| `-r`, `--rst` | `27` | RESET GPIO |
| `-t`, `--time` | `10` | How many seconds `watch` runs |

The tool never writes the GT911's configuration.
