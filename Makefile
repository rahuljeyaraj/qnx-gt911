# SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
# SPDX-License-Identifier: Apache-2.0
#
# Builds the mtouch plug-in libmtouch-gt911.so for QNX SDP 8.0 (aarch64le)
# with qcc, and runs the host unit tests. See docs/build.md.
#
#   make          build build/aarch64le/libmtouch-gt911.so and the Pi
#                 check tool gt911-check (needs the SDP environment,
#                 source <sdp>/qnxsdp-env.sh, and RPI_GPIO_INC)
#   make SIM=1    build build/aarch64le-sim/libmtouch-gt911.so with the
#                 simulated GT911 inside (option backend=sim)
#   make check    build and run the host tests (gcc, no SDP needed)
#   make clean    remove build/
#   make help     list the targets

# mtouch loads libmtouch-<driver>.so for "driver = <driver>" in
# mtouch.conf, so the file has no version suffix. The soname has one.
NAME	= libmtouch-gt911.so
SONAME	= $(NAME).1

# SIM=1 adds the simulated GT911 (sim/ and its adapter) to the plug-in
# and builds into its own directory, so the two builds never mix
# objects. The SIM build has no check tool.
SIM	?=
ifeq ($(SIM),)
OUT	= build/aarch64le
SIM_SRCS =
SIM_CFLAGS =
else ifeq ($(SIM),1)
OUT	= build/aarch64le-sim
SIM_SRCS = sim/gt911_sim.c sim/gt911_script.c
SIM_CFLAGS = -DGT911_SIM -Isim
else
$(error SIM must be 1 or unset)
endif
TARGET	= $(OUT)/$(NAME)
TOOL	= $(OUT)/gt911-check

# Directory holding sys/rpi_gpio.h from QNX's rpi-gpio project
# (<checkout>/resmgr/public). Required: the header is not in the SDP and
# not in this repository.
RPI_GPIO_INC ?=
RPI_GPIO_URL = https://gitlab.com/qnx/projects/rpi-gpio

QCC	= qcc -Vgcc_ntoaarch64le
NM	= ntoaarch64-nm

# Each source file is built with one of two flag sets:
#   QNX   mtouch glue, QNX platform code and tools; QNX OS and mtouch
#         (input/) headers
#   PORT  portable C99; only standard C headers, also built by the host
#         tests
QNX_SRCS = src/gt911_mtouch.c src/gt911_qnx.c
PORT_SRCS = src/gt911.c src/gt911_contacts.c src/gt911_core.c \
	src/gt911_report.c src/gt911_state.c \
	$(if $(SIM_SRCS),src/gt911_simdev.c)

QNX_CFLAGS = -std=gnu11 -Wall -Wextra -Werror -I$(RPI_GPIO_INC)
PORT_CFLAGS = -std=c99 -Wall -Wextra -Werror

# Only the two entry points mtouch looks up are visible outside the
# plug-in.
COMMON_CFLAGS = -O2 -g -fPIC -fvisibility=hidden $(SIM_CFLAGS) $(DEPFLAGS)
EXPORTS	= mtouch_driver_init mtouch_driver_fini
# Header dependencies. qcc ignores a bare -MMD, so pass it to the
# preprocessor directly, which also needs the object name (-MT).
DEPFLAGS = -Wp,-MMD,$(@:.o=.d),-MP,-MT,$@
# The mtouch functions the plug-in calls are resolved from the mtouch
# process that loads it, so no library is linked for them.
LDFLAGS = -shared -Wl,-h$(SONAME)

QNX_OBJS = $(QNX_SRCS:src/%.c=$(OUT)/%.o)
PORT_OBJS = $(PORT_SRCS:src/%.c=$(OUT)/%.o)
SIM_OBJS = $(SIM_SRCS:sim/%.c=$(OUT)/%.o)
OBJS	= $(QNX_OBJS) $(PORT_OBJS) $(SIM_OBJS)
# The tool links the platform layer and the protocol layer of the
# plug-in build, but not the mtouch glue.
TOOL_OBJS = $(OUT)/gt911-check.o $(OUT)/gt911_qnx.o $(PORT_OBJS)

.DEFAULT_GOAL = all
.PHONY: all check clean help
# qcc can leave a partial object behind when the compiler fails.
.DELETE_ON_ERROR:

# Goals that run qcc. check, clean and help work without the SDP.
QCC_GOALS = $(filter-out check clean help,$(or $(MAKECMDGOALS),all))

ifneq ($(QCC_GOALS),)
ifeq ($(QNX_TARGET),)
$(error QNX_TARGET is not set. Run "source <sdp>/qnxsdp-env.sh" first; see docs/build.md)
endif
ifeq ($(RPI_GPIO_INC),)
$(error RPI_GPIO_INC is not set. Clone $(RPI_GPIO_URL) and pass RPI_GPIO_INC=<checkout>/resmgr/public; see docs/build.md)
endif
ifeq ($(wildcard $(RPI_GPIO_INC)/sys/rpi_gpio.h),)
$(error $(RPI_GPIO_INC)/sys/rpi_gpio.h not found. RPI_GPIO_INC must name <checkout>/resmgr/public of $(RPI_GPIO_URL))
endif
endif

all: $(TARGET) $(if $(SIM_SRCS),,$(TOOL))

# The symbol check fails the build if an entry point is not exported or
# if any other symbol of the driver is.
$(TARGET): $(OBJS)
	$(QCC) $(LDFLAGS) -o $@ $(OBJS)
	@syms=$$($(NM) -D --defined-only $@ | tr -d '\r'); \
	for s in $(EXPORTS); do \
		echo "$$syms" | grep -qw "$$s" || \
		    { echo "$@: $$s is not exported" >&2; rm -f $@; exit 1; }; \
	done; \
	if echo "$$syms" | grep -E ' (gt911|sim)_' >&2; then \
		echo "$@: exports the symbols above" >&2; rm -f $@; exit 1; \
	fi

$(TOOL): $(TOOL_OBJS)
	$(QCC) -o $@ $(TOOL_OBJS)

$(QNX_OBJS): $(OUT)/%.o: src/%.c | $(OUT)
	$(QCC) $(COMMON_CFLAGS) $(QNX_CFLAGS) -c -o $@ $<

$(OUT)/gt911-check.o: tools/gt911-check.c | $(OUT)
	$(QCC) $(COMMON_CFLAGS) $(QNX_CFLAGS) -Isrc -c -o $@ $<

$(PORT_OBJS): $(OUT)/%.o: src/%.c | $(OUT)
	$(QCC) $(COMMON_CFLAGS) $(PORT_CFLAGS) -c -o $@ $<

$(SIM_OBJS): $(OUT)/%.o: sim/%.c | $(OUT)
	$(QCC) $(COMMON_CFLAGS) $(PORT_CFLAGS) -c -o $@ $<

$(OUT):
	mkdir -p $@

check:
	$(MAKE) -C tests check

clean:
	rm -rf build

help:
	@echo "Targets:"
	@echo "  all    build $(TARGET) and $(TOOL)"
	@echo "         (default; needs the QNX SDP and RPI_GPIO_INC)"
	@echo "         with SIM=1: the plug-in with the simulated GT911,"
	@echo "         in build/aarch64le-sim"
	@echo "  check  build and run the host tests (needs gcc)"
	@echo "  clean  remove build/"

# Header dependencies from the last qcc build. Read only for qcc goals: on
# Windows they hold drive-letter paths that other hosts' make rejects.
ifneq ($(QCC_GOALS),)
-include $(OBJS:.o=.d) $(OUT)/gt911-check.d
endif
