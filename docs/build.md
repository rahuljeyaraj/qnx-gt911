<!--
SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
SPDX-License-Identifier: Apache-2.0
-->

# Building

The driver is an mtouch plug-in, `libmtouch-gt911.so`, built with `qcc`
from your own QNX Software Development Platform (SDP) 8.0 installation.
This repository contains no SDP files.

## What you need

- QNX SDP 8.0 with the mtouch headers (`target/qnx/usr/include/input`).
- A checkout of QNX's [rpi-gpio](https://gitlab.com/qnx/projects/rpi-gpio)
  project, for its header `sys/rpi_gpio.h`. It is not part of the SDP
  and not included here.
- A shell to run the SDP's environment script and `make`: Git Bash on
  Windows, or a shell on Linux.
- For the host tests only: gcc and GNU make on Linux, or in WSL on
  Windows. The host tests need no SDP.

Keep the SDP and the checkout in paths without spaces.

## Build the driver

```sh
git clone https://gitlab.com/qnx/projects/rpi-gpio.git <rpi-gpio>
source <sdp>/qnxsdp-env.sh
make RPI_GPIO_INC=<rpi-gpio>/resmgr/public
```

`qnxsdp-env.sh` sets `QNX_HOST` and `QNX_TARGET` and puts `qcc` and the
SDP's `make` on the `PATH`. `RPI_GPIO_INC` names the directory that holds
`sys/rpi_gpio.h`. Without either, `make` stops and says what is missing.

The result is `build/aarch64le/libmtouch-gt911.so`, and the check tool
`build/aarch64le/gt911-check` for the Pi (see
[hardware-setup.md](hardware-setup.md)). The build fails if
the plug-in exports anything besides the two functions mtouch calls,
`mtouch_driver_init` and `mtouch_driver_fini`. `make clean` removes
`build/`.

## Build with the simulated GT911

```sh
make SIM=1 RPI_GPIO_INC=<rpi-gpio>/resmgr/public
```

builds `build/aarch64le-sim/libmtouch-gt911.so`, the plug-in with a
simulated GT911 inside, for trying the driver with mtouch and Screen
without a touch panel (option `backend=sim`, see
[usage.md](usage.md#the-simulator-build)). The two builds use separate
directories; the check tool is built only without `SIM`.

## Run the host tests

The GT911 protocol code is plain C99 and is tested on the build machine,
so the tests need no hardware:

```sh
make check
```

On Windows, run it in WSL:

```sh
wsl make -C /mnt/c/<path>/qnx-gt911 check
```

CI runs the same tests with sanitizers:

```sh
make -C tests check CC=gcc CFLAGS="-Wall -Wextra -Werror -fsanitize=address,undefined -g"
```

## Next

[usage.md](usage.md) describes the configuration and how to run the
driver; [testing.md](testing.md) lists the tests, on the build machine
and on the Pi.
