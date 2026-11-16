# SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
# SPDX-License-Identifier: Apache-2.0
#
# Host unit tests for the portable driver code. Needs a C99 compiler and
# GNU make, no QNX SDP.
#
#   make check
#   make check CC=gcc CFLAGS="-Wall -Wextra -Werror -fsanitize=address,undefined -g"

CC	?= cc
CFLAGS	?= -Wall -Wextra -Werror -g
# Kept out of CFLAGS so a CFLAGS given on the command line cannot drop it.
STD	= -std=c99 -pedantic
CPPFLAGS += -I../src -I../sim

BUILD	= ../build/host
TESTS	= test_report test_contacts test_sim test_script test_proto \
	  test_simdev test_recovery
BINS	= $(TESTS:%=$(BUILD)/%)

# Sources each test program links besides its own file and the harness.
SRCS_test_report = ../src/gt911_report.c
SRCS_test_contacts = ../src/gt911_contacts.c
SRCS_test_sim = ../sim/gt911_sim.c
SRCS_test_script = ../sim/gt911_script.c ../sim/gt911_sim.c
SRCS_test_proto = ../src/gt911.c ../src/gt911_report.c ../sim/gt911_sim.c
SRCS_test_simdev = ../src/gt911_simdev.c ../src/gt911.c ../src/gt911_report.c \
    ../src/gt911_contacts.c ../sim/gt911_script.c ../sim/gt911_sim.c
SRCS_test_recovery = ../src/gt911_state.c ../src/gt911_core.c \
    ../src/gt911_simdev.c ../src/gt911.c ../src/gt911_report.c \
    ../src/gt911_contacts.c ../sim/gt911_script.c ../sim/gt911_sim.c

HARNESS	= t.c t.h
HDRS	= $(wildcard ../src/*.h ../sim/*.h)

.PHONY: all check clean FORCE
.DELETE_ON_ERROR:

all: $(BINS)

check: $(BINS)
	@fail=0; \
	for t in $(BINS); do \
		echo "# $${t##*/}"; \
		$$t || fail=1; \
	done; \
	exit $$fail

# Rebuild everything when the compiler or the flags change, so a run with
# sanitizers never reuses binaries built without them.
$(BUILD)/flags: FORCE | $(BUILD)
	@echo '$(CC) $(STD) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS)' | \
	    cmp -s - $@ || \
	    echo '$(CC) $(STD) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS)' > $@

.SECONDEXPANSION:
$(BINS): $(BUILD)/%: %.c $$(SRCS_$$*) $(HARNESS) $(HDRS) $(BUILD)/flags \
    | $(BUILD)
	$(CC) $(STD) $(CPPFLAGS) $(CFLAGS) -o $@ $< t.c $(SRCS_$*) $(LDFLAGS)

$(BUILD):
	mkdir -p $@

clean:
	rm -rf $(BUILD)
