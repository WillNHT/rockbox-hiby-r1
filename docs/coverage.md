---
title: Test coverage - the floor, the ceiling, and why not 100%
---

Measured on 2026-12-10: **before** is `master` at `e99ba7e`, **after** is that
plus two fixes and three new test files (`edge_test.c` in `tools/stick_test` and
`tools/canvas_test`, `api_test.c` in `tools/jpeg_test`). The existing tests were
not changed. The commands are under [Reproducing](#reproducing).

## In short

* **"100% bug-free" cannot be shown by testing, for this code or any other.**
  The proof is [below](#1-bug-free-is-not-decidable). Both bugs this pass found
  were on lines the old tests ran, with every assertion passing.
* **100% line coverage of the R1 firmware cannot be reached either.** The R1
  build compiles about half the C in the tree. About 1.3% of what it does compile
  only runs on the R1's own hardware. Some lines are dead code that cannot run
  anywhere.
* **The host suites are at their ceiling.** They test `stick.c`, `canvas.c`,
  `canvas_glue.c` and `jpeg_load.c`, and cover **99.92%** of their lines,
  up from 92.42%. The two lines left over are proven unreachable below.
* **The whole simulator build is at 8.6%.** No simulator script opens a
  plugin, and only the AAC codec gets played.

## Bugs found and fixed

Both bugs are undefined behaviour that UBSan found while the suites ran. On the
R1 neither one changed what was drawn or decoded with today's compiler. They are
fixed so that a compiler upgrade or a new optimisation level cannot change that.
Status: **tested**. Neither fix is **device-verified**.

| | Where | What | Evidence |
| --- | --- | --- | --- |
| 1 | `apps/canvas.c`, `rounded_sdf_q4()` | It shifted a rect's origin, its far edges and the radius left by 4. All of these can be negative: a rect may start off the surface. ISO C leaves a left shift of a negative value undefined. GCC defines it, so the device drew correctly. Changed to `* 16`. | UBSan on `canvas_test`: `left shift of negative value -20` at `canvas.c:663`. Clean after the fix. |
| 2 | `apps/recorder/jpeg_load.c`, DC decode | `HUFF_EXTEND(r, s)` ran on every DC coefficient. For category 0 (a DC value equal to the last one, which ordinary files are full of) it evaluates `BIT_N(-1)`, a shift by -1. **GCC does not define that either.** The CPU masks the count, and the result came out 0 by luck. Now skipped when `s == 0`, as the AC path already did. | UBSan `shift exponent -1 is negative` on the first seed. The suite now checks shift counts and fails on the old decoder. Old and new decoders give the same status, size and pixels on all 28,014 decodes: every seed and bad file, plus 2000 mutations of each. |

## The floor: what the tests run today

### Host suites (`make test` in the three tool directories)

| File | Lines before | Lines after | Branches before | Branches after |
| --- | --- | --- | --- | --- |
| `apps/stick.c` | 720 / 825 (87.3%) | **825 / 825 (100%)** | 458 / 585 (78.3%) | 543 / 585 (92.8%) |
| `apps/canvas.c` | 630 / 689 (91.4%) | **687 / 689 (99.7%)** | 362 / 481 (75.3%) | 430 / 481 (89.4%) |
| `apps/canvas_glue.c` | 35 / 35 (100%) | 35 / 35 (100%) | 12 / 14 | 12 / 14 |
| `apps/recorder/jpeg_load.c` | 899 / 924 (97.3%) | **925 / 925 (100%)** | 412 / 464 (88.8%) | 435 / 466 (93.3%) |
| headers | 20 / 20 | 20 / 20 | 5 / 6 | 5 / 6 |
| **Total** | **2304 / 2493 (92.42%)** | **2492 / 2494 (99.92%)** | **1249 / 1550 (80.6%)** | **1425 / 1552 (91.8%)** |

Functions went from 132 / 140 to 140 / 140. The fix added one line to `jpeg_load.c`
(`if (s)`), and both of its branches are taken. `jpeg_load.c` counts the lines
the harness compiles: `HAVE_ALBUMART` is off there, so the ID3-unsync and
Vorbis-base64 readers are not in these figures.

What the new tests found missing before: a dial turned anticlockwise never
produced a step; a fired hold that slid back to the centre never reported its end;
the decoder ran with no Huffman tables, with a custom output format, with a
progress callback and with the buffer-size query, all for the first time; and most
of the config validator's fallbacks had never been taken.

### The simulator (`tools/simctl`, every script)

The CI simulator job's sequence (smoke, library, the golden images of every theme,
layering, audiobooks), then the four scripts CI does not run (settings, plate,
shuffle/repeat toggle, bluetooth), on a build compiled with `--coverage`:

| Part of the build | Files | Executable lines | Before | After |
| --- | --- | --- | --- | --- |
| Core (`rockboxui`) | 312 | 58,857 | 21,916 (37.2%) | 21,876 (37.2%) |
| Codecs | 319 | 42,675 | 1,471 (3.4%) | 1,471 (3.4%) |
| Plugins | 558 | 171,800 | 0 (0%) | 0 (0%) |
| **Whole build** | 1,189 | 273,332 | **23,387 (8.6%)** | **23,347 of 273,333 (8.5%)** |
| Fork-owned files (the CLAUDE.md table) | 25 | 11,553 | 5,504 (47.6%) | 5,510 (47.7%) |

No simulator script was added, so the after column shows nothing regressed,
not progress. Every script passed in both runs, and every golden image matched.
Covers are decoded and cards are drawn in those images, so this is also a pixel
check of both fixes.

The two runs differ by about 40 lines, all in code driven by threads and
real-time audio: `buffering.c` -39, `thread.c` -7, `playback.c` -2, `metadata.c`
-1, `ab_play.c` +6 and `hiby_bluetooth.c` +2. The exception is `jpeg_load.c` +1,
which is the line the fix added. That is run-to-run noise, of the order of
+/-50 lines, and comes from scheduling rather than from the change.

## The ceiling

### 1. Bug-free is not decidable

"This program has no bugs" means its behaviour meets a specification. That is a
property of the program's semantics, and it is non-trivial: some programs have
it and some do not. **Rice's theorem** says that no algorithm decides a
non-trivial semantic property for every program. Running tests is such an
algorithm, so no suite, however large, can certify "bug-free" in general.

A single test run also only checks the inputs it uses. A decoder with 2^(8n)
possible n-byte files cannot be tried on all of them, so testing shows that bugs
are present, never that they are absent.

This pass gives a concrete case. `canvas.c:663` and `jpeg_load.c:1875` were both
**covered** before it, and every assertion on them passed. Both were bugs, and it
took a sanitizer to see them. Coverage measures which lines ran. It does not
measure whether they were right.

### 2. Most of the tree is not the R1's

| | Files | Non-blank lines |
| --- | --- | --- |
| C, C++ and asm in the repository | 6,480 | 1,900,814 |
| ... of which host tools, `utils/`, the simulator, Android | 963 | 253,152 |
| `.c`/`.S` in `firmware/`, `apps/`, `lib/`, `bootloader/` | 3,121 | 1,265,844 |
| ... of which the R1 build compiles | 1,142 | 648,265 (51.2%) |

The other 617,579 lines are drivers and assembly for other players and other CPUs.
They are never compiled for the R1, so **no R1 test can execute them**. Covering
them would mean building, and finding a way to run, each of Rockbox's other
targets, and most of those have no emulator.

### 3. About 1.3% of the R1 build only runs on an R1

The device build has an estimated **259,600** executable lines. 256,306 of them
are in files the simulator also compiles. Another 33 C files exist only on the
device, about 3,300 executable lines (7,636 non-blank, at the 0.436
executable-to-non-blank ratio of the shared files): ALSA, the Linux framebuffer,
`/dev/input`, sysfs, the USB gadget and DAC, Bluetooth RX, Wi-Fi
(`apps/hiby_wifi.c`), the AXP2101 PMIC and the LEDs. In the simulator, SDL
stand-ins take their place.

**The ceiling for any test that runs off the device is therefore about 98.7% of
the R1 build.** The rest needs the hardware, or an emulator of the R1's SoC and
peripherals, which does not exist.

### 4. Some lines cannot run anywhere

Whether a given line can ever run is undecidable in general (the halting problem
reduces to it), so the exact ceiling of the whole build cannot be computed, only
bounded. For the four host-tested modules it can be computed exactly, because the
two lines left are provably dead:

* **`canvas.c:510`, `radius = 1;` in `box_blur_axis()`.** The function is
  `static`. Its only two calls, both in `canvas_blur()`, pass `small_radius`,
  which was set to `radius >> 2` and then raised to 1 if lower. The argument is
  therefore always >= 1, and `radius < 1` is never true. ∎
* **`canvas.c:942`, `return 0;` when `n == 0` in `canvas_average()`.** It is
  reached only after `clip_to_surface()` succeeded, and `canvas_rect_intersect()`
  succeeds only when `c.w > 0` and `c.h > 0`. The row loop starts at
  `c.y + sy/2`, where `sy` is 1 if `c.h <= 32` and `c.h/32` otherwise. Either way
  `sy/2 < c.h`, so the first row is inside the rect, and likewise the first
  column. The inner body runs at least once, `n >= 1`, and `!n` is never true. ∎

So the four modules' ceiling is **2492 / 2494 = 99.92%, and the suites are at
it.** Deleting the two defensive lines would make it read 100%. They were kept:
removing them would only make the number look better, and would remove a guard
against a future caller.

Branch coverage has no ceiling worked out here. The two dead lines put it at most
1550 / 1552, and the other 125 untaken branches have not been sorted into
reachable and not.

## What would raise the floor next

Ordered by how many lines each would reach:

1. **Plugins, 0% of 171,800 lines.** A simctl script that opens a plugin, or a
   test plugin run headless.
2. **The fork's own UI files in the simulator.** The fork-owned files sit at
   about 48%, with `tagtree.c`, `skin_tokens.c`, `wps.c`, `ab_ui.c`, `ab_play.c`
   and `skin_touchsupport.c` all under 40%. A host harness like `stick_test`
   suits pure logic such as `stick_glue.c`, `stick_config.c` and the audiobook
   database. The rest needs simctl scripts.
3. **Codecs, 3.4%.** The fixtures are all AAC. A fixture per format, decoded by
   `lib/rbcodec/test`, would reach the others.
4. **Branches in the host-tested modules, 91.8%.** 125 branches are still to be
   sorted into reachable and not.

## Reproducing

Host suites: the Makefiles as they are, with `--coverage` added, then `gcovr`
(`pip install gcovr`):

```sh
W="-std=gnu99 -Wall -Wextra -Wno-unused-parameter"
make -C tools/stick_test  test CFLAGS="-O0 -g $W -I../../apps --coverage" LDFLAGS="-lm --coverage"
make -C tools/canvas_test test CFLAGS="-O0 -g $W -I../../apps --coverage" LDFLAGS="--coverage"
SAN="-fsanitize=address -fsanitize=integer-divide-by-zero,bounds,null,vla-bound,shift-exponent -fno-sanitize-recover=all"
make -C tools/jpeg_test test SAN="$SAN --coverage" \
  CFLAGS="-O0 -g -std=gnu99 -Wall -Wno-pointer-sign -fno-omit-frame-pointer $SAN -Istubs -I../../apps/recorder --coverage"
gcovr -r . --filter apps/ && gcovr -r . --filter apps/ --txt-metric branch
```

The simulator: configure as the CI job does, append `--coverage` to `GCCOPTS`,
`LDOPTS` and `GLOBAL_LDOPTS` in the generated `Makefile`, build, and run the job's
simctl steps. gcov writes its data when `rockboxui` exits through `quit`, so a
script that times out adds nothing. Then, from the build directory:

```sh
gcovr -r <source> --object-directory . --gcov-ignore-errors=all \
      --merge-mode-functions=separate --json -o sim.json .
```

`separate` is needed because `jpeg_load.c` is compiled twice, into the core and
into the plugin library, with different functions. The R1 device build's file
list comes from `tools/configure --target=hibyr1 --type=N` and the `*SRC`
variables of its Makefile. It has to be preprocessed with a stand-in for the MIPS
compiler that drops `-m` flags, since only preprocessing is needed.

Do not measure the simulator while other heavy jobs run. The instrumented build
is slower, the golden images' elapsed-time digit follows real-time audio, and
the layering script has a 60-second limit. On this pass, with the suites running
alongside on 4 cores, Snappy-Animated shot08 came out a second behind and
layering timed out. Run again on an idle machine, the same build passed both.
