<!--
SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
SPDX-License-Identifier: Apache-2.0
-->

# Porting notes

Where the driver's code comes from, and what was changed in the code
taken from elsewhere.

## Sources

| Our file | Comes from |
|---|---|
| `src/gt911.c` | Zephyr RTOS `drivers/input/input_gt911.c` at commit `c4647e2491ff956f312fe6935ef3fe98623a12eb`, Apache-2.0, ported |
| `src/gt911.h`, `src/gt911_reg.h`, `src/gt911_report.c`, `.h` | our own, from the GT911 programming guide and datasheet |
| `src/gt911_contacts.c`, `src/gt911_state.c`, `src/gt911_core.c` and their headers | our own |
| `src/gt911_mtouch.c` | our own, written to QNX's mtouch driver interface |
| `src/gt911_qnx.c`, `.h`, `src/gt911_simdev.c`, `.h` | our own |
| `sim/` | our own, from the GT911 programming guide and datasheet only, not from any driver's code |
| `tests/`, `tools/` | our own |

No code comes from GPL drivers for the GT911, and no text, tables or
figures come from Goodix documents: the comments state the facts the
code relies on and cite the section of the guide or datasheet.

## The Zephyr port

The port came in two commits, so its diff shows every change:

1. `import: add Zephyr input_gt911.c at c4647e2491ff` adds the upstream
   file unchanged, as `src/gt911.c`. Its commit message names the
   origin, licence, URL and full commit.
2. `gt911: port the Zephyr GT911 driver to a portable core` turns it
   into the protocol layer.

The file keeps Zephyr's copyright lines (NXP, Mark Olsson, Teslabs
Engineering S.L.), adds ours and says that it was changed. Zephyr ships
no `NOTICE` file, so [NOTICE](../NOTICE) has only this project's line.

### Kept from Zephyr

- The order of the reset and address selection.
- The product ID probe, with the other I2C address as a fallback.
- Reading the configuration and checking its checksum before it is
  used.
- Finding releases by the track IDs that are gone from a report (now in
  the contact layer, `src/gt911_contacts.c`).

### Removed

Everything that belongs to Zephyr's driver model: the device tree and
Kconfig settings, the work queue, the interrupt and timer callbacks,
power management and the input events. The layer reaches the chip
through four bus operations (`struct gt911_bus_ops` in `src/gt911.h`:
one I2C transfer, the INT and RESET pins, a delay), keeps no global
state, runs on its caller's thread and returns 0 or a positive `errno`
value. Register names come from `src/gt911_reg.h`.

### Changed

1. **Reports.** The status byte and every point are read in one
   transfer, and the status is cleared only after that read succeeds.
   Zephyr clears the status before it reads the points, so a failed
   point read loses the report. While the status is set, the chip keeps
   the report and signals it again (programming guide, section 5).
2. **Configuration writes.** The configuration is written only with
   `cfg_write=1` and only when a field the options set differs from the
   chip's, keeping the chip's version byte. Zephyr writes the whole
   block back at every start, and every write goes to the chip's flash.
3. **Waiting after the reset.** After the INT pin is released, the
   driver waits as section 4.3 of the programming guide asks before it
   talks to the chip. Zephyr reads the product ID and writes the
   configuration at once.
4. **Bad point counts.** A report that counts more points than the chip
   may have is dropped and counted. Zephyr clamps the count and uses
   the data.
5. **Track IDs.** The chip's track ID is not used as a slot number. The
   contact layer maps track IDs to its own slots, so a track ID outside
   the expected range cannot index past them.
6. **ESD check and recovery.** The driver arms the chip's ESD check
   (programming guide, section 3.1) and reads it once a second; a chip
   that has re-initialised itself is set up again. The state machine in
   `src/gt911_state.c` recovers from I2C faults, an unplugged panel and
   missing or storming INT pulses ([architecture.md](architecture.md)).
7. **Chips.** Only a GT911 is accepted. Zephyr also accepts other Goodix
   chips, which this driver has not been tested with.

Also new: a configuration with a bad checksum, version 0 or a touch
number outside 1 to 5 is reported instead of failing the probe; reports
still work, but the driver never writes over it.

### Later Zephyr changes

`src/gt911.c` is rewritten too far for a new upstream version to be
imported over it. To take a later Zephyr change, compare upstream
`input_gt911.c` between `c4647e2491ff` and the new commit and apply
what fits by hand, with the upstream commit named in the commit
message.
