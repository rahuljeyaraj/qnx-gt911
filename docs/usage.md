<!--
SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
SPDX-License-Identifier: Apache-2.0
-->

# Usage

The driver is a plug-in for QNX's touch service, `mtouch`. mtouch reads
a configuration file, loads `libmtouch-<driver>.so` for each section,
and passes the touches the plug-in reports on to Screen. This page
describes the configuration, how to run the driver, what it does when
the panel or its wiring fails, and the build with a simulated GT911 for
trying the driver without a touch panel.

## The mtouch.conf section

```
begin mtouch
  driver = gt911
  display = 1
  options = i2c=/dev/i2c1,addr=0x5d,int_gpio=4,rst_gpio=27
end mtouch
```

- `driver = gt911` makes mtouch load `libmtouch-gt911.so`. When the file
  is not in `/system/lib`, put its directory in `LD_LIBRARY_PATH`.
- `display` is the Screen display the touch screen belongs to, as a
  number. On the Raspberry Pi 4 Quick Start Target Image the HDMI
  display is `1`.
- `options` is one line of `key=value` pairs separated by commas,
  without spaces. They are listed below.
- `scaling` (optional) names a file that maps touch coordinates to the
  display; see "Mapping touches to the display".

[config/mtouch.conf.example](../config/mtouch.conf.example) has the
section with every option described.

## Options

An unknown key or a bad value stops the driver from starting; the
system log (`slog2info`) says which option is wrong.

| Option | Default | Meaning |
|---|---|---|
| `i2c` | `/dev/i2c1` | I2C device the GT911 is on |
| `addr` | `0x5d` | I2C address: `0x5d` or `0x14`. The driver selects it while it resets the chip |
| `int_gpio` | `4` | GPIO (BCM number, 0-27) wired to the GT911's INT |
| `rst_gpio` | `27` | GPIO (BCM number, 0-27) wired to the GT911's RESET; not the INT pin |
| `width`, `height` | the chip's | size of the touch area reported to mtouch, in touch units. Leave them out unless the chip's own values are wrong |
| `swap_xy` | `0` | `1`: swap the X and Y axes |
| `invert_x`, `invert_y` | `0` | `1`: mirror that axis |
| `max_touch` | the chip's | number of fingers reported, 1-5. Fingers beyond it are not reported |
| `cfg_write` | `0` | `1`: let the driver write `x_max`, `y_max`, `max_touch` and `int_mode` into the chip when they differ from its configuration |
| `x_max`, `y_max` | keep | chip resolution to write (with `cfg_write=1`) |
| `int_mode` | keep | INT mode to write (with `cfg_write=1`): `0` rising edge, `1` falling edge, `2` low level, `3` high level |
| `priority` | `21` | priority of the driver's thread, 1-255 |
| `verbose` | `0` | `1`: log the settings at start-up, and the counters once a second when a fault counter has changed |
| `backend` | `i2c` | `sim`: use the simulated GT911 instead of the I2C bus and the GPIO pins; only in a build with `SIM=1` |
| `sim_script` | none | with `backend=sim`: scenario file the simulated chip plays from the start |
| `sim_ctl` | none | with `backend=sim`: control file, read once a second, run and deleted |

The GT911 keeps its configuration in its own memory. Without
`cfg_write=1` the driver never changes it, and `max_touch` only limits
what the driver reports.

### Mounting

`swap_xy`, `invert_x` and `invert_y` correct a panel that is mounted
rotated or mirrored. The driver swaps first, then mirrors, and reports
a touch area whose width and height are swapped too. For a panel turned
by 90 degrees, use `swap_xy=1` with one of the two `invert` options.

### Contact IDs

Each finger keeps one contact ID from touch to release. The IDs are
0 to `max_touch` - 1: a new finger takes the lowest free one.

## Mapping touches to the display

The driver reports coordinates in the chip's resolution, for example
800x480. mtouch maps them to the display:

- **No `scaling` line:** the touch area is scaled to the display's
  resolution. This fits a panel that covers the whole display.
- **A `scaling` file:** each line is `<width>x<height>:mode=<mode>` for
  one display resolution. The file needs a line for the display's
  resolution: touches are not mapped correctly without one. `mode=scale`
  scales the touch area to the display; `mode=direct` passes the
  coordinates through unchanged, for a display with the chip's
  resolution. The system's
  `/system/etc/system/config/scaling.conf` explains the other modes.

```
1024x600:mode=scale
800x480:mode=direct
```

## Running the driver

### Next to the system's mtouch

mtouch in debug mode (`-d`) loads the driver but does not connect to
Screen, so it can run next to the system's own mtouch, as an ordinary
user in the `i2c` and `gpio` groups:

```sh
LD_LIBRARY_PATH=<dir>:$LD_LIBRARY_PATH mtouch -d -v -c <dir>/mtouch.conf
```

`-v` prints every touch mtouch receives (`inject seqid … x … y …`) to
the system log. Stop this mtouch with `kill <pid>`, never by name:
`slay mtouch` targets every mtouch.

### Instead of the system's mtouch

For Screen applications to get the touches, the driver's mtouch must be
the one connected to Screen. As root:

1. Note how the system's mtouch was started: `pidin -p <pid> arg`. On
   the Quick Start Target Image it is
   `mtouch -c /system/etc/system/config/mtouch.conf -r`.
2. Stop it: `kill <pid>`.
3. Start mtouch with the driver's configuration (without `-d`):
   `LD_LIBRARY_PATH=<dir>:$LD_LIBRARY_PATH mtouch -c <dir>/mtouch.conf`.
4. To go back, stop that mtouch by its pid and start the system's one
   again exactly as it was started.

Stop the driver's mtouch while no finger is on the panel; see the
[known limitations](../README.md#known-limitations).

### Running under plms

QNX's platform lifecycle manager, `plms`, can start mtouch with the
driver once the I2C and GPIO resource managers are up, and start it
again if it ends. A component for it, also in
[config/plms.conf.example](../config/plms.conf.example):

```
component "gt911_touch" {
    task "main" {
        command = "/system/bin/mtouch"
        args = "-U <user> -c <dir>/mtouch.conf"
        env = ["LD_LIBRARY_PATH=<dir>:/proc/boot:/system/lib:/system/lib/dll"]
        waitfor_pathname("/dev/gpio/msg", 100, 10000)
        waitfor_pathname("/dev/i2c1", 100, 10000)
        exec()
    }
    task "recovery" {
        repair = "RESTART"
        max_tries = 5
        wait_time = 500
    }
    start_sequence = ["main"]
}
```

- Stop the system's mtouch first, as above: only one mtouch can serve
  Screen.
- Check the file with `plms -d <file>`, then start the component as
  root with `plms -s gt911_touch <file>`.
- With `repair = "RESTART"`, plms starts mtouch again when it ends.
  Screen applications that are running get touches again from the new
  mtouch without being restarted. The plms documentation describes
  `max_tries` and `wait_time`.
- If plms itself is started with `LD_LIBRARY_PATH` set, put the
  driver's directory in that path too.
- Stopping plms does not stop the mtouch it started; stop that one too,
  by its pid.
- `plms` and its library `libplms.so.1` are part of the QNX SDP; copy
  them to the target if its image does not have them.

### Which user mtouch runs as

mtouch has to start as root: it asks Screen for a privileged
connection, which Screen refuses to other users. An mtouch started as
another user, for example with the `user` setting of a plms task, logs
`screen_context_create failed` and tries again, and Screen gets no
touches.

`-U <user>` makes mtouch switch to that user once the driver has
started and mtouch is connected to Screen; the log then shows
`switched to user setup [<user>]`. The driver opens the I2C device and
rpi_gpio while it starts and keeps them open. Use a user in the `i2c`
and `gpio` groups, such as `qnxuser` on the Quick Start Target Image.
When plms starts mtouch again, it starts as root again and switches
again.

In debug mode (`-d`), mtouch does not connect to Screen and can run as
that user from the start.

### Running with a security policy

A QNX security policy gives a process a type, and its rules say what a
process of that type may do.
[config/secpol.txt.example](../config/secpol.txt.example) has the rules
for an mtouch that runs this driver, with the type `mtouch_t` and a
comment for each right. Put them in your own policy and compile that with
`secpolcompile`. With the policy in force, start mtouch as root with its
type:

```sh
on -T mtouch_t mtouch -c <dir>/mtouch.conf -U <user> &
```

- mtouch still starts as root, for its connection to Screen, and switches
  to the `-U` user. Root has only the rights of the type here.
- mtouch changes to the type `mtouch_t__run` after its start.
  `pidin -f an_U` shows the type and the user.
- The type needs no right to the hardware. The driver reaches the GT911
  through the I2C driver and `rpi_gpio`.
- The type needs `setuid` and `setgid` for the `-U` user and all its
  groups. `id <user>` shows them.
- Under `plms`, put `stype = "mtouch_t"` in the task. Without a policy
  `plms` ignores it.

### Starting at boot

On the Raspberry Pi 4 Quick Start Target Image, the system starts its
own mtouch from `/system/etc/startup/post_startup.sh` before it starts
`rpi_gpio`, so the driver cannot run in that mtouch. Instead,
[config/start-touch.sh.example](../config/start-touch.sh.example)
replaces it with the driver's mtouch under plms once the system is up:
it waits for the GPIO resource manager, the I2C bus and Screen, stops
the system's mtouch, and starts the `gt911_touch` component.

1. Put `libmtouch-gt911.so`, `mtouch.conf`, `plms.conf` (from
   `config/plms.conf.example`) and `start-touch.sh` (from
   `config/start-touch.sh.example`) in one directory, such as
   `/data/gt911`. Add `plms` and `libplms.so.1` if the image has no
   plms. Set that directory in `plms.conf` and `start-touch.sh`, and
   make `start-touch.sh` executable.
2. As root, keep a copy of `/system/etc/startup/post_startup.sh`, then
   add this line before its final `exit 0`:
   ```
   /data/gt911/start-touch.sh &
   ```
3. Reboot. `pidin -f anU | grep mtouch` shows one mtouch, running as the
   user given with `-U`. The script logs to `start-touch.log` in its
   directory.

To boot with the system's mtouch again, put the original
`post_startup.sh` back. An update of the system partition replaces the
file, so add the line again after one.

### Running with other GPIO drivers

On the Raspberry Pi 4, `rpi_gpio` owns the GPIO interrupt and passes
pin events to its clients as pulses. Each pin can have one event
client: a second client asking for events on the same pin gets
`EBUSY`.

- The driver takes events on the INT pin (`int_gpio`, GPIO4 by
  default) and drives the RESET pin (`rst_gpio`, GPIO27 by default).
  Other drivers can take events on other pins through rpi_gpio at the
  same time.
- Other drivers that need GPIO interrupts should get them from rpi_gpio
  too, rather than attaching the GPIO interrupt themselves.
- Each driver runs in its own process, and each can be a plms component
  of its own with its own `recovery` task, so plms restarts only the
  one that ended.
- Other devices on the same I2C bus need other addresses than the
  GT911's (`0x5d` or `0x14`). The driver does not change the bus speed,
  which applies to every device on the bus.

### What the driver logs

All lines go to the system log under `gt911`:

- At start-up, one line with the chip's firmware, address, resolution,
  number of points and INT edge, and the driver version. If the chip
  does not answer, the reason and
  `GT911 not answering yet; until it does, mtouch gets <w>x<h>, <n> points`.
- If the driver does not start (a bad option, a chip that is not a
  GT911, no size known), the reason, then `driver <version> not
  started`. mtouch may go on running without the driver, so check the
  log after starting it.
- Every change of state, with its reason, such as
  `RUN -> RECOVERY: I2C transfers failed`, followed by the counters.
- Faults: failed report reads and ESD checks, reports with a bad point
  count, more fingers than `max_touch`. Each kind is logged at most a
  few times a second; the rest are counted.
- When the driver stops, its counters.

## Recovery

The driver recovers from faults of the panel and its wiring by itself;
[architecture.md](architecture.md#faults) has the details. What you see:

| What happens | What the driver does | In the log |
|---|---|---|
| A single I2C transfer fails | reads the report again when the chip signals it again | `report read failed` |
| The panel is unplugged, or stops answering | lifts every finger, resets the chip every second until it answers, then reports touches again | `RUN -> RECOVERY: I2C transfers failed`, later `RECOVERY -> RUN: chip set up again` |
| The chip re-initialises itself, as after an electrostatic discharge | lifts every finger, sets the chip up again | `RUN -> REINIT: …`, `REINIT -> RUN: …` |
| INT edges stop arriving | reads the reports on a timer until INT pulses come again | `RUN -> POLL: …`, `POLL -> RUN: INT pulses again` |
| INT pulses with no report behind them | lifts every finger, resets the chip | `RUN -> RECOVERY: INT pulses with no report (INT storm)` |
| The panel is not there when mtouch starts | starts anyway and retries every second; tells mtouch the chip's size once it answers | `INIT -> RECOVERY: the chip did not start`, later `touch area now <w>x<h>, <n> points` |

The counters after each change say how many of each fault were seen.

## Known limitations

The known limitations are listed in the
[README](../README.md#known-limitations).

## The simulator build

A build with `SIM=1` contains a simulated GT911 behind the same
interface the I2C bus and the GPIO pins use. With `backend=sim`, mtouch
and Screen get touches from a script instead of a panel, so the whole
path from the driver to a Screen application can be tried without
hardware.

```sh
make SIM=1 RPI_GPIO_INC=<rpi-gpio>/resmgr/public
```

The result is `build/aarch64le-sim/libmtouch-gt911.so`. It also works
with `backend=i2c` (the default), as the normal build does.

```
begin mtouch
  driver = gt911
  display = 1
  options = backend=sim,sim_script=<dir>/sim.script,sim_ctl=<dir>/ctl
end mtouch
```

The simulated chip has the configuration of a 7" panel: 800x480, 5
points, falling-edge INT. The `i2c`, `addr`, `int_gpio` and `rst_gpio`
options are not used.

### Scenario files

`sim_script` names a scenario that starts when the driver starts,
before it first talks to the simulated chip, so a scenario that begins
with `0 mute <ms>` starts with the panel unplugged. One command per
line:

```
<delay_ms> <command> [arguments]
```

`delay_ms` is the time since the line before. `#` starts a comment.

| Command | What the simulated chip does |
|---|---|
| `down <id> <x> <y>` | a finger with track ID `id` touches at `x`, `y` |
| `move <id> <x> <y>` | finger `id` moves |
| `up <id>` | finger `id` lifts |
| `esd` | the chip re-initialises itself, as after an electrostatic discharge |
| `mute <ms>` | the panel does not answer for `ms` milliseconds, as if unplugged |
| `nack <n>` | the next `n` I2C transfers are not acknowledged |
| `stuck <ms>` | INT does not move for `ms` milliseconds |
| `storm <n>` | `n` INT pulses with no report behind them |
| `sda` | SDA is held low until the next chip reset |
| `bad` | the next report has a bad point count |
| `loop` | start again from the first line |

Track IDs are the chip's numbers for the fingers, 0-255; mtouch sees
the driver's contact IDs instead. A scenario has at most 64 commands.
[config/sim.script.example](../config/sim.script.example) taps, drags,
spreads two fingers, then starts again.

### The control file

`sim_ctl` names a file the driver looks for once a second. If it is
there, its lines (in the scenario format) start at once, next to the
scenario, and the file is deleted:

```sh
echo "0 down 0 400 240" > <dir>/ctl
echo "0 up 0" > <dir>/ctl
printf '0 nack 3\n' > <dir>/ctl
```

A file with a line that is not a command is not run; the log names the
line.
