---
title: Display benchmark
---

Measures what the R1's panel, its framebuffer driver and its CPU can do, on
the player, and writes it to the card. The [rendering
overhaul](rendering-overhaul.md) is planned on these numbers instead of on
guesses about the hardware.

## Running it

**System > Debug (Keep Out!) > Display benchmark**

| Item | Takes | What it does | File |
| --- | --- | --- | --- |
| Measure | 2 min | Everything that needs nobody. Leave the player alone. Power stops it at the next section | `measure_NN.txt` |
| Check by eye | 3 min | Eleven patterns with a question after each, then 16 s of circling a finger | `eyes_NN.txt` |
| Trace normal use | a minute | Records the next 4096 presents while you use the player. Come back to the same item to save it | `trace_NN.txt` |

The files are in `/display_bench/` on the card. Each section's name is on the
card before the section runs: a report that breaks off names what hung. The
sections that ask the driver for something unusual are the last ones.

A full set is five files, one flash:

1. Measure, with playback stopped.
2. Measure, while a FLAC plays: the difference is what the codec costs.
3. Check by eye, in a dim room at normal brightness.
4. Trace: scroll a long list, drag the volume dial, change tracks on the Now
   Playing screen, open and leave a menu. About a minute, then save.
5. Trace the screen that bothers you most.

## Is the report itself right?

Look at these before any number:

* `version` has to be the build you flashed, and the last line `END`.
* `[scene]` has to have the sums the simulator gives for the same commit
  (CI prints them in the *Display benchmark* step of the `simulator` job).
  Different means the device draws other pixels than the simulator, and
  simulator screenshots prove nothing until that is understood. `user font`
  is only the same with the same font.
* `on the panel's plane same` says that what was drawn is also what the driver
  put in the memory the panel scans.
* `tear.on purpose` in the eye check is broken on purpose. **No** is the right
  answer. A Yes means you cannot see tearing on this panel, and then the other
  tearing answers say nothing.

## What each part decides

| Section | Look at | Decides |
| --- | --- | --- |
| `[fb]` | planes in memory and in use, pixel format | Room for a third plane; whether colours need converting |
| `[vsync]` | `RESULT refresh` | The frame budget. The mode's name says 62 Hz |
| `[vsync]` | `RESULT vblanks a frame` | wait+pan near 2.0: the driver's pan waits by itself, and the engine's own wait halves the frame rate. Drop the wait |
| `[pace]` | work against frame time | How much work fits before a frame is missed, with each way of flipping |
| `[mem]` | `fb plane` against `ram` | Slow reads from the plane: compose in RAM, copy once. Fast: compose in place |
| `[px]` | ns a pixel, `line`/`ram`/`plane` | Which blend the compositor uses, and whether to work a row at a time in cache. 384,000 pixels x ns = a full frame |
| `[px]` | `32 to 565 dith` | Whether composing in 32 bits is affordable, against the banding answer |
| `[engine]` | `px copied`, time by size | What today's present path costs. The number to beat |
| `[draw]` | text, shadow, blur | What may be drawn every frame and what has to be cached in a surface |
| `[sched]` | `preempted`, `sleep(1)` | How evenly a frame can be started; whether presenting needs a thread of its own |
| `[planes]` | `RESULT planes` | Anything but 0 wrong is a bug in the present path, with the step and place it happened |
| `[power]` | `picture after it` | Whether the planes survive the screen going off |
| `[probe]` | what the driver agrees to | Triple buffering, 32 bpp. It only asks, it never switches |
| `[eyes]` | `tear.*` | Which way of flipping is clean on the real panel |
| `[eyes]` | `half rate` | Whether a steady 31 fps is good enough where 62 does not fit |
| `[eyes]` | `cache` | Specks: the CPU cache is not flushed to the panel's memory |
| `[touch]` | `sample to flip` | How far a dragged thing lags the finger, and where the time goes |
| trace | present sizes, threads, `start_us` | What real screens ask for: the load to design for, and who presents behind whose back |

## Known without a device

The driver runs in the test harness (below), which counts what it copies:

* A full update copies the frame twice, and the second copy goes to the plane
  that is on display, before the flip.
* Each plane remembers one rectangle of what it missed. Two 32x32 changes in
  opposite corners by turns copy 373,000 of the 384,000 pixels each time.

What either costs, and whether the first can be seen as tearing, is for the
R1 to say.

## Tests

```sh
make -C tools/display_test test   # the driver and the benchmark, seconds
make -C tools/display_test mips   # the same as R1 code, under qemu
```

The harness builds the R1's own `lcd-linuxfb.c`, `lcd-layers.c` and
`display_bench.c` against a panel that is not there, with a refresh rate and
faults of its choosing. The benchmark has to report that panel as it is and to
notice each fault. `tools/simctl/tests/display_bench.txt` runs the screens in
the simulator.

None of this has a real panel, cache or driver in it. Times from the harness
and from the simulator mean nothing for the R1.
