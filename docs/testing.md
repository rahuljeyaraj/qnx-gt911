<!--
SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
SPDX-License-Identifier: Apache-2.0
-->

# Testing

The driver is tested at three levels: host tests on the build machine,
the plug-in with a simulated GT911 on the Raspberry Pi 4, and the Pi's
I2C bus and pins with the check tool. Each check below says what passes.

## Host tests

The GT911 protocol layer, the contact tracking, the simulated GT911,
its scenario player and the simulator backend of the plug-in are plain
C99. They are tested with gcc on the build machine, against the
simulated chip:

```sh
make check
```

On Windows, run it in WSL: `wsl make -C /mnt/c/<path>/qnx-gt911 check`.
CI runs the same tests with the address and undefined-behaviour
sanitizers:

```sh
make -C tests check CC=gcc CFLAGS="-Wall -Wextra -Werror -fsanitize=address,undefined -g"
```

**Pass:** every test program prints only `ok` lines and `make` exits
with status 0.

What they cover:

- The reset sequence meets every minimum time of the GT911 programming
  guide that the simulator checks, for both I2C addresses.
- Probe: a GT911, another chip, a bad configuration, no answer, an
  answer at the other address.
- The configuration is written only with `cfg_write=1` and only when a
  field differs.
- Reports: parsing, the status cleared only after a good read, bad
  point counts dropped, the ESD check.
- Contacts: stable IDs, one release per finger, the mounting transform.
- The simulator backend: its clock, INT events only while INT is armed,
  scenario and control lines, and the example scenario in
  [config/](../config/sim.script.example) played through the contacts.

## The plug-in with the simulated GT911

These checks need the Pi with QNX and a build with `SIM=1` (see
[usage.md](usage.md#the-simulator-build)). They test the plug-in in
mtouch, and with Screen, without a touch panel.

Copy `build/aarch64le-sim/libmtouch-gt911.so`,
[config/sim.script.example](../config/sim.script.example) (as
`sim.script`) and a configuration to one directory on the Pi:

```
begin mtouch
  driver = gt911
  display = 1
  options = backend=sim,sim_script=<dir>/sim.script,sim_ctl=<dir>/ctl,verbose=1
end mtouch
```

### mtouch without Screen

As a user in the `i2c` and `gpio` groups, next to the system's mtouch:

```sh
cd <dir>
LD_LIBRARY_PATH=$PWD:$LD_LIBRARY_PATH mtouch -d -v -c $PWD/sim.conf &
```

Then read `slog2info`; stop mtouch with `kill <pid>`.

**Pass:**

- `gt911[INFO]: GT911 fw 1060 at 0x5d on the simulator, 800x480, 5
  points, INT falling, driver <version>` and `attached to mtouch0`.
- The `inject seqid … x … y …` lines follow the scenario: `400,240`
  (tap); `100,240` to `600,240` (drag); `350,240` with `450,240`, then
  `200,240` with `600,240` (two fingers); `600,240` and `650,240` alone;
  then the same again.
- After `kill`: `Detaching mtouch driver`, then the driver's counters,
  with `I2C errors 0` and `bad reports 0`.

**Options**, one run each, with three fingers from the control file
(`printf '0 down 0 100 50\n0 down 1 200 60\n0 down 2 300 70\n' > ctl`):

| Options added | Pass |
|---|---|
| `swap_xy=1,invert_x=1,max_touch=2` | `x 429 y 100` and `x 419 y 200`; the third finger is missing and `more than 2 fingers` is logged |
| `invert_y=1` | `x 100 y 429`, `x 200 y 419`, `x 300 y 409` |
| `invert_x=1,invert_y=1` | `x 699 y 429`, `x 599 y 419`, `x 499 y 409` |
| `foo=1` | `unknown option 'foo'`, `driver <version> not started` |

**Faults**, through the control file while mtouch runs:

| Control line | Pass |
|---|---|
| `0 esd` | `the chip re-initialised itself (ESD check)`; the counters show `ESD re-inits 1` |
| `0 down 5 700 400` then `100 bad` | `dropped a report with more points than the chip reports`; the finger stays at `700,400` |
| `0 nack 3` (finger down) | three `report read failed` lines, then the finger goes on |
| `0 up 5` then `0 jump` in one file | `line 2 is not a command`; the finger stays down |

### With Screen

As root, replace the system's mtouch with one running the same
configuration (see [usage.md](usage.md#instead-of-the-systems-mtouch)),
then run a Screen application that logs the
`SCREEN_EVENT_MTOUCH_TOUCH`, `_MOVE` and `_RELEASE` events with their
`SCREEN_PROPERTY_TOUCH_ID` and `SCREEN_PROPERTY_SOURCE_POSITION`.
Afterwards start the system's mtouch again exactly as before.

**Pass**, for one loop of the example scenario:

- Each finger gives exactly one TOUCH, then MOVEs, then one RELEASE,
  all with the same touch ID.
- The two fingers have different IDs and keep them.
- When the left finger of the two lifts, there is one RELEASE for it
  and the other finger goes on moving.
- No event for the IDs no finger used.
- No `mtouch called a callback outside process_packet` line in the log.

**Mapping**, with a display of another resolution than 800x480: without
a `scaling` line, the tap at `400,240` arrives in the middle of the
display; with a `scaling` file whose line for the display's resolution
says `mode=direct`, it arrives at `400,240`.

## The Pi's I2C bus and pins

`gt911-check` tests the I2C bus and the INT and RESET pins on the Pi,
with one jumper wire and no touch panel. See
[hardware-setup.md](hardware-setup.md).
