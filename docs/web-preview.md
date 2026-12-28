---
title: The web preview
---

The player's UI, live on a phone:
[R1 preview](https://claude.ai/artifact/RKMRbEsBAKKShWhKYeKXJp), a Claude
artifact only its owner can open until they share it. It is for trying a
change by hand before it is worth a flash.

Nothing in it is redrawn. `tools/webpreview/build.sh` compiles the simulator -
the firmware's own UI, skin engine, stick and themes - to WebAssembly, and the
page is a player's body round its framebuffer. A change to the firmware is in
the preview once it is built again, and the golden images hold it to the same
pixels as the simulator.

## Using it

The screen takes the stick as the R1's does, and the five keys do what they do
on the device: Power is a tap, or a hold for the lock, the screen or a
shutdown. On a computer, Enter is Power, up and down the volume, left and right
the track keys. **Setup** has the theme, the screen at the R1's real size,
sound, the USB cable and a fresh card. The version in the header is the build,
as in *System > Rockbox Info*.

The card holds the 29-track test library, three audiobooks, three radio
stations and two months of made-up listening for For You. What you change on it
lasts until the page is reloaded.

## What it cannot tell you

It is at best **sim-checked** ([CLAUDE.md](https://github.com/WillNHT/rockbox-hiby-r1/blob/master/CLAUDE.md),
Claims). It shares the UI code with the R1, not the drivers:

* speed - a phone is faster than an X1600, and nothing here is slowed down;
* the touch panel, the LCD's colours, the LED;
* audio out, Bluetooth, Wi-Fi, the real battery (it stays at 99%), USB beyond
  its screen, the bootloader.

Of the plugins, the games and emulators the size of the firmware are left out,
and so are `test_gfx` and `test_disk`, which time the hardware. The codecs are
AAC, MP3 and FLAC.

## Building it

```sh
tools/webpreview/build.sh                  # into build-web/, the page in build-web/dist
python3 -m http.server -d build-web/dist   # try it
```

It needs what the simulator needs, less SDL: gcc, perl, zip, ffmpeg and node.
Emscripten is pinned, and fetched into `~/.cache/rockbox-emsdk` the first time.
A build is about a minute, a rebuild seconds.

Any [simctl](https://github.com/WillNHT/rockbox-hiby-r1/blob/master/tools/simctl/README.md)
script runs on it without a browser or an X server, in a second or two, for its
clock is the script's:

```sh
RBSIM_DIR=$PWD/build-web tools/webpreview/simctl.sh tools/simctl/tests/library.txt /tmp/shots
```

and the goldens, which have to match before it is updated:

```sh
SIMCTL=tools/webpreview/simctl.sh MASKS=tools/webpreview/masks.txt \
  RBSIM_DIR=$PWD/build-web bash tools/simctl/golden.sh
```

## Updating it

The `web-preview` job in `build.yml` does all of the above on every functional
change, and its `web-preview` artifact is the `dist` directory. Whether built
there or here, its three files - `index.html`, `rockbox.js`, `player.txt` - go
over the same Claude artifact, slug `c4eb4d6b-581e-47fe-a6d0-6ff38a2e5c41`, so
the link on the phone's home screen stays good. Only a Claude session of the
artifact's owner can do that; CI cannot.

## How it is put together

| File | What it is |
| --- | --- |
| `build.sh`, `cc`, `sdl2-config` | configure and make as for the simulator, with a compiler wrapper |
| `shim/`, `sdl-web.c` | as much of SDL2 as the simulator uses: threads as fibers, a clock, the screen, touches, keys, audio |
| `modules.c`, `localize.py`, `module-marks.c` | codecs and plugins, linked in rather than loaded |
| `card.sh`, `pack.py` | the card, and the one file the page downloads |
| `index.html` | the page |
| `run.cjs`, `simctl.sh`, `masks.txt` | scripts and goldens under Node |

No upstream file is changed for it. A new driver call the simulator makes shows
up as an undefined symbol at the link; it goes in `sdl-web.c`.
