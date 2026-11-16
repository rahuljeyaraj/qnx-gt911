<!--
SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
SPDX-License-Identifier: Apache-2.0
-->

# Contributing to qnx-gt911

Thank you for helping. This file covers how code is written, how commits
look, and how changes get merged. Please read it before opening a pull
request.

## Issues

- **Bugs:** open an issue with the bug form. It asks for the driver
  version, SDP version, BSP build, board, touch panel, the `mtouch.conf`
  section, the steps to reproduce and the `slog2info` output.
- **Features and larger design changes:** open an issue first, so the
  design can be discussed before code is written.
- **Security problems:** never in a public issue. See
  [SECURITY.md](SECURITY.md).
- **Problems in QNX, the BSP, `mtouch`, Screen or the I2C and GPIO
  drivers:** report them to QNX through their own channels. An issue
  here may describe our workaround and link to that report.
- A bug in released code gets an issue before the fix, so users can find
  it and the changelog can link it.

## What may go in the repository

- **Nothing from the QNX SDP.** No QNX headers, libraries, or code copied
  from samples installed with the SDP. Source files only `#include` QNX
  headers. The SDP licence does not allow giving those files to others.
- **Code you wrote, or code under a licence compatible with Apache-2.0.**
  Ported code keeps every upstream copyright line and states that it was
  changed (see "Licence headers" below).
- **No code copied or paraphrased from GPL drivers** (such as the Linux
  `goodix` driver) or from vendor code that is not open source.
- **Use the GT911 datasheet and programming guide as the reference and
  cite the section.** State facts in your own words: do not copy text,
  tables or figures from vendor documents, and do not add the documents
  themselves.

## Code style

C code follows FreeBSD [style(9)](https://man.freebsd.org/cgi/man.cgi?query=style&sektion=9).
[.clang-format](.clang-format) is taken from `freebsd-src`, and CI checks
it with clang-format 18.1.8. Use exactly that release: others within
18.1, such as the one Ubuntu 24.04 packages, format some code
differently.

```sh
pip install clang-format==18.1.8
clang-format -i path/to/file.c
```

The points that matter most:

- Tabs 8 wide, 80 columns. Return type on its own line. Function opening
  brace on its own line. `return (x);`.
- `/* */` comments only.
- `snake_case` names. Non-static symbols in the driver start with
  `gt911_`, those of the simulator with `sim_` and those of the test
  harness with `t_`; everything else is `static`. Macros and enum values
  are `UPPER_CASE`.
- Register definitions live in `gt911_reg.h` as `GT911_<REG>` and
  `GT911_<REG>_<FIELD>`. No magic numbers in code.
- Functions return `0` or a positive `errno` value.
- Error paths use `goto` to labels named for what they undo, such as
  `out_close_i2c`.
- Compare pointers with `NULL` and integers with `0` explicitly.
- Use `bool` and the fixed-width integer types. No typedefs for structs.
- No commented-out code and no `#if 0`.
- Code builds with `-Wall -Wextra -Werror`.

Formatting-only changes go in their own commit, and that commit is added
to [.git-blame-ignore-revs](.git-blame-ignore-revs).

## Comments

Comments describe the code as it is now. History belongs in commit
messages.

- Explain **why**, not what the next line does.
- Each non-static function and each major routine gets a comment above
  it: what it does, which thread calls it (mtouch's thread or the
  driver's event thread), which lock it expects, and what it returns.
- Datasheet and programming guide references name the document and the
  section, so a reader can check them.
- Workarounds cite the bug or erratum ID and the issue tracking it.
- Every `TODO(#n)` names an open issue.
- Full sentences in plain English. No names or dates in comments.
- No Doxygen.

## Licence headers

Every file starts with an SPDX header:

```c
/*
 * SPDX-FileCopyrightText: 2026 Your Name
 * SPDX-License-Identifier: Apache-2.0
 */
```

Files that cannot hold a comment are listed in [REUSE.toml](REUSE.toml).
Check with `reuse lint` before you push.

Ported files keep every upstream copyright line, add yours, and say where
the code came from:

```c
/*
 * SPDX-FileCopyrightText: <year> <upstream copyright holder>
 * SPDX-FileCopyrightText: 2026 Your Name
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from <project> <path> (commit <sha>).
 * Changed for QNX mtouch; see git history for details.
 */
```

Ported code arrives in two commits: first the upstream files unchanged
(`import: add <project> <file> at <sha>`, with the origin, licence, URL
and commit in the body), then the port. The second diff shows exactly
what changed.

## Commits

Commit messages use the `area: summary` form used by FreeBSD, Linux and
Zephyr:

```
gt911: clear the buffer status only after a good read

The driver cleared the buffer status before it read the touch points.
When the point read failed on I2C, the report was lost and a finger
could stay down in Screen.

Read the status and the points in one transfer and clear the status
only after that read succeeds (GT911 programming guide, section 5).

Tested on Raspberry Pi 4B + 7" GT911 panel, SDP 8.0.x, BSP build <n>:
held SDA low during a swipe; the I2C errors were logged and no finger
stayed down.

Closes: #14
Assisted-by: Claude:claude-opus-5-5
Signed-off-by: Your Name <you@example.com>
```

- **Areas:** `gt911`, `mtouch`, `i2c`, `build`, `docs`, `ci`, `tests`,
  `tools`, `import`.
- **Subject:** imperative mood, 72 characters or fewer, no full stop.
- **Body:** wrapped at 72 columns. It says what was wrong, why this is
  the fix, and how it was tested: on hardware (board, SDP version, BSP
  build, touch panel), build only, or host tests.
- **One logical change per commit, and every commit builds.** Squash
  `fixup!` and work-in-progress commits before opening the pull request.
- **Trailers, in this order:**
  1. `Fixes: <12-char sha> ("subject")` when fixing an earlier commit
  2. `Closes: #n` or `Link: <url>`
  3. `Assisted-by:` when an AI tool helped
  4. `Signed-off-by:`

### Developer Certificate of Origin

Every commit is signed off under the
[Developer Certificate of Origin 1.1](https://developercertificate.org/).
The sign-off states that you have the right to submit the change under
the project's licence. Add it with `git commit -s`, or for a whole
branch:

```sh
git rebase --signoff main
```

The `Signed-off-by:` name and email must match the commit author. CI
rejects commits without it.

### AI assistance

AI coding tools may be used. A commit they helped with carries an
`Assisted-by:` trailer naming the tool and model, in the form
`AGENT:MODEL`, for example `Assisted-by: Claude:claude-opus-5-5`. This
follows the
[Linux kernel](https://docs.kernel.org/next/process/coding-assistants.html)
and [Zephyr](https://docs.zephyrproject.org/latest/contribute/guidelines.html)
conventions. Ordinary tools such as compilers, git and editors are not
listed. `Co-authored-by:` is not used for AI tools.

An AI tool never adds `Signed-off-by:`. Only a person can certify the
DCO. The person who signs off has reviewed and tested every line and is
responsible for the change, whoever or whatever typed it. The
maintainer's own AI-assisted commits follow the same rule.

## Branches and pull requests

- `main` always builds and passes CI. It is never force-pushed and its
  history is linear.
- Work on a short-lived topic branch with one topic, such as
  `fix/gt911-status-clear`, `feat/swap-xy` or `docs/wiring`.
- Every change goes through a pull request, the maintainer's included.
  CI must pass before merging.
- Rebase on `main` to pick up new changes; do not merge `main` into your
  branch.
- Pull requests are merged with "Rebase and merge", so each commit lands
  on `main` as written. Keep commits clean before review.
- Fill in the pull request template: what and why, how it was tested,
  and the checklist.
- User-visible changes get an entry under `Unreleased` in
  [CHANGELOG.md](CHANGELOG.md).

## Continuous integration

CI runs on every pull request and every push to `main`:

| Check | What it does |
|---|---|
| format | clang-format 18.1.8 `--dry-run --Werror` on changed C files, or on all of them when `.clang-format` or the clang-format release changes |
| licence | `reuse lint` |
| commits | subject format, body present, `Signed-off-by:` present, no `fixup!` or `WIP` |
| host-tests | `make -C tests check` with gcc and the address and undefined-behaviour sanitizers (from the first code commit on) |
| spelling | `codespell` |

CI cannot build the driver, because the QNX SDP is not available on
public CI runners. The maintainer builds with `qcc` and runs the
hardware tests before every release, and the release notes say what was
tested.
