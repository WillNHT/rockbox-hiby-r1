#!/usr/bin/env python3
"""Generate the Snappy family of .wps files.

Snappy Animated and Snappy Radio share most of their layout, the sheen's
schedule is random-walked, and the dial border's stops are computed;
typing those out is how coordinates drift, so the geometry is stated once,
here, and the files are generated.

    python3 themes/gen_skins.py      (run from the rockbox/ directory)

Writes themes/wps/SnappyAnimated.wps and SnappyRadio.wps, and SnappyV2.wps,
which is written in HTML and CSS (themes/src/SnappyV2.html) and compiled by
themes/wpsc.py.
"""
import io
import math
import random
import struct

import wpsc

ACCENT = "D9E021"
INK    = "F4F2EE"
GROUND = "0C0D0E"
DIM    = "3A3B3D"

W, H = 480, 800
MARGIN = 30

# ----------------------------------------------------------------- pieces

# The header row. The battery column on the right runs from its bar at
# y=26 to the bottom of its percentage at 82, and the clock on the left is
# the same widget on the other side of that row: same line, same height,
# same inverted face, an icon and then the number.
#
# It used to be a 44 px slab that the sleep timer and the volume number
# took turns borrowing, which meant the one thing the corner is for was the
# one thing it was often not showing. The bar under the header says what
# the volume is doing, all the time and without a number nobody reads, so
# the clock keeps the corner.
ROW_Y, ROW_B = 26, 82
CLOCK_Y, CLOCK_H = 48, 34       # the battery percentage's own row
CLOCK_X, CLOCK_W = 30, 144      # "88:88" in the 31 px face is 81 px

HEADER = """#
# Header
# ======
# Clock
# Set like the battery percentage on the other side of the row: an
# inverted box of the same height on the same line. No icon: the time is
# the whole widget, centred in a box that runs the full width of the
# column, up to the shuffle label.
#
# Unlabelled, so always drawn. The corner used to be shared with the sleep
# timer and the volume number, which meant the one thing it is for was the
# one thing it was often not showing.
#
# Locked, a padlock stands left of the time, as the battery's icon stands
# left of its number. It used to be a LOCKED banner across the playlist row.
%%V(%d,%d,%d,%d,3)
%%Vs(invert)%%ac%%?mh<%%xd(lock,2)|>%%cH:%%cM
#""" % (CLOCK_X, CLOCK_Y, CLOCK_W, CLOCK_H) + """
# Shuffle
# 10 px clear of the clock box, which ends at x=174
%V(184,28,94,22,2)
SHF%xd(O,%ps)
#
# Repeat
%V(184,58,94,22,2)
%?mm<RPT%xd(Ob)|RPT%xd(O)|RP1%xd(O)|RND%xd(O)|A-B%xd(O)>
#
# Bluetooth: grey off, white on, blue connected
%V(280,28,21,22,-)
%xd(bt,%BT)
#
# Under the rune, Wi-Fi: grey off, white on, blue joined. The jack playing
# beside the headset, or receiving, takes its place while it lasts.
%V(280,58,21,22,-)
%?Bw<%xd(wired)|%?Br<%xd(wifi,%WF)|%xd(rx,1)|%xd(rx,2)>>
#
# Battery bar
%V(-168,26,-30,18,-)
%bl(0,0,138,18,bb,backdrop,bb_backdrop)
#
# Battery percentage
%V(-168,48,-30,34,3)
%Vs(invert)%ac%?bp<%xd(Bb)|%xd(Ba)> %bl%%
#
# Volume bar
# Above the clock, in the battery bar's place on the other side of the
# row but not its look: the volume's own stripes, and the checker once it
# is past 0 dB, so the two bars are never read as the same thing. Under
# it the same stripes in grey, all the way across (vb_track.bmp, grey on
# the transparent magenta): the track the level runs along.
%Vl(volbar,30,26,138,18,-)
%pv(0,0,138,18,vb,backdrop,vb_track)
%?if(%pv, >, 0)<%pv(0,0,138,18,vb_too_loud,backdrop,vb_track)>
#
"""

# The playlist row. Last of all: declared in HEADER the backdrop viewport
# painted it straight over (#85). Its name comes from %pn - a saved
# playlist, the folder being played, or the database view it was started
# from - and scrolls when it is too long for the row.
PLNAME = """#
# Playlist
# ========
%Vl(plname,30,112,-30,34,3)
%Vt(0)
%s%al%?pn<%pn|>"""

BATT_BAR = "%bl(0,0,138,18,bb,backdrop,bb_backdrop)"

# Receiving: a PC or phone playing to the player (%Bm, docs/mods/
# bluetooth-hiby-x1600.md). The receiver view (2) is the sender's screen,
# where the cover and the track were: its name, its track as its AVRCP
# player reports it, and its volume. The band keeps the peak meter, which
# the sender's audio moves. Both (3) keeps the player's screen and gives
# the band to the sender. A sender with no player to report (a PC with
# nothing that tells it) shows its name.
RX_ENABLES = ("%?if(%Bm,=,2)<%Vd(rxfrom)%Vd(rxstate)%Vd(rxtitle)%Vd(rxartist)"
              "%Vd(rxalbum)%Vd(rxtime)%Vd(rxvol)%Vd(pm_long)>"
              "%?if(%Bm,=,3)<%Vd(rxs1)%Vd(rxs2)>")


def rx_views(band_y):
    """The receiving viewports, the band's two lines at band_y. %Vt(0):
    over a skin's backdrop, where it has one."""
    return """#
# Receiving
# =========
%%Vl(rxfrom,30,170,-30,30,2)
%%Vt(0)
%%Vf(%s)
%%al%%sFROM %%Bn
#
%%Vl(rxstate,30,206,-30,30,2)
%%Vt(0)
%%al%%?Bs<STOPPED|PLAYING|PAUSED>
#
%%Vl(rxtitle,30,244,-30,240,4)
%%Vt(0)
%%Bb
#
%%Vl(rxartist,30,492,-30,40,3)
%%Vt(0)
%%al%%s%%?Ba<%%Ba|>
#
%%Vl(rxalbum,30,536,-30,30,2)
%%Vt(0)
%%al%%s%%?Bl<%%Bl|>
#
%%Vl(rxtime,30,688,-30,40,3)
%%Vt(0)
%%al%%?Be<%%Be|>%%ar%%?Bd<%%Bd|>
#
%%Vl(rxvol,30,768,-30,30,2)
%%Vt(0)
%%alPC VOLUME%%ar%%?Bv<%%Bv%%%%|-->
#
%%Vl(rxs1,30,%d,-30,30,2)
%%Vt(0)
%%Vf(%s)
%%al%%sFROM %%Bn%%ar%%?Bs<|PLAYING|PAUSED>
#
%%Vl(rxs2,30,%d,-30,36,3)
%%Vt(0)
%%al%%s%%?Bt<%%Bt%%?Ba< - %%Ba|>|receiving>""" % (ACCENT, band_y + 6, ACCENT,
                                                band_y + 38)


PRELOAD = """%Fl(2,24-GeistMono-SemiBold.fnt)
%Fl(3,31-GeistMono-SemiBold.fnt)
%Fl(4,44-GeistMono-SemiBold.fnt)
%Fl(5,58-GeistMono-SemiBold.fnt)
%xl(B,batt_wps.bmp,2,0,2)
%xl(O,off_on.bmp,48,0,2)
%xl(bt,bt.bmp,0,0,4)
%xl(wifi,wifi.bmp,0,0,3)
%xl(lock,lock.bmp,8,6,2)
%xl(wired,wired.bmp,0,0)
%xl(rx,rx.bmp,0,0,2)
%xl(vb,vb.bmp)
%xl(vb_track,vb_track.bmp)
%xl(bb,bb.bmp)
%xl(vb_backdrop,vb_backdrop.bmp)
%xl(vb_too_loud,vb_too_loud.bmp)
%xl(bb_backdrop,bb_backdrop.bmp)"""


def march(name, x, y, w, h, stops, ms, thick=3, colour=None, tail=None):
    """A bright segment travelling clockwise around a rectangle.

    Returns (enable_lines, viewport_lines). The caller decides what gates
    the enables - the dial border wraps them in %?if(%sd...).

    Two viewports, not one per stop: the segment lying along the top and
    bottom, and the one standing along the sides. Each %an frame shows the
    one for its side and moves it there with %Vx, so the segments are drawn
    once and a frame only puts the same layer somewhere else.
    """
    colour = colour or ACCENT
    tail = tail or INK
    per_side_x = max(1, stops * w // (2 * (w + h)))
    per_side_y = max(1, (stops - 2 * per_side_x) // 2)
    segw = w // per_side_x
    segh = h // per_side_y

    box = []
    for i in range(per_side_x):                      # top, left to right
        box.append((x + i * segw, y - thick, segw, thick))
    for i in range(per_side_y):                      # right, down
        box.append((x + w, y + i * segh, thick, segh))
    for i in range(per_side_x - 1, -1, -1):          # bottom, right to left
        box.append((x + i * segw, y + h, segw, thick))
    for i in range(per_side_y - 1, -1, -1):          # left, up
        box.append((x - thick, y + i * segh, thick, segh))

    n = len(box)
    home = {"h": box[0], "v": box[per_side_x]}
    en = []
    for i, (bx, by, bw, bh) in enumerate(box):
        k = "h" if bh == thick else "v"
        en.append("%%?if(%%an(%d,%d),=,%d)<%%Vd(%s%s)%%Vx(%s%s,%d,%d)>"
                  % (n, ms, i + 1, name, k, name, k,
                     bx - home[k][0], by - home[k][1]))
    vp = []
    for k, (bx, by, bw, bh) in sorted(home.items()):
        vp.append("%%Vl(%s%s,%d,%d,%d,%d,-)" % (name, k, bx, by, bw, bh))
        # %Vt(0): clear to the layer underneath rather than to the
        # viewport background. On a skin with a backdrop (%Cb, a
        # theme .bmp, %VB) that is the picture; on one without it there is no layer and skin_layer.c
        # falls back to the opaque clear this always did.
        vp.append("%Vt(0)")
        vp.append("%%dr(0,0,-,-,%s,%s)" % (colour, tail))
    return en, vp


def dial_border(x, y, w, h, ms=60, stops=12):
    """The volume bar, while the stick's dial is armed.

    The dial used to draw a ring around the thumb. A ring around a thumb
    going in circles is a second thing to watch, on top of the one that
    matters, and it sat wherever the hand happened to be. %sd lets the skin
    say it instead, in the place the user is already looking: a rim around
    the volume bar with a segment marching round it.

    Everything here is inside the %sd branch, and %an only costs the skin
    its 20 fps while it is actually being drawn - see animation_enabled in
    wps_internals.h - so a skin that is otherwise still stays still.
    """
    en, vp = march("vd", x, y, w, h, stops, ms, thick=3)
    out = ["#",
           "# The volume dial, armed",
           "# =====================",
           "# See dial_border() in themes/gen_skins.py.",
           "%?if(%sd,=,1)<%Vd(vdrim)>"]
    out += ["%%?if(%%sd,=,1)<%s>" % e for e in en]
    out += ["#",
            "%%Vl(vdrim,%d,%d,%d,%d,-)" % (x - 3, y - 3, w + 6, h + 6),
            "%%dr(0,0,-,2,%s,%s)" % (ACCENT, ACCENT),
            "%%dr(0,%d,-,2,%s,%s)" % (h + 4, ACCENT, ACCENT),
            "%%dr(0,0,2,-,%s,%s)" % (ACCENT, ACCENT),
            "%%dr(%d,0,2,-,%s,%s)" % (w + 4, ACCENT, ACCENT),
            "#"]
    out += vp
    return out


def band(y, meter_h=78, h=82, codec=True):
    """The peak meter, the codec column, and the transport states that
    share their rectangle.

    No paused badge: the two bars drawn over the meter said nothing the
    stopped meter did not already say, and said it on top of it.

    No playlist position either. It is in the footer, where it belongs;
    having it alternate with the sample rate as well meant the same
    "1 of 2279" appeared twice on the panel, in two places, out of phase.

    codec=False drops the codec column: a station's bit rate is how the
    file was ripped, not something the radio has to say, and it flickered
    on every recording change. The meter keeps its width - across the whole
    panel it was a wall - and the caller has the column for its own.
    """
    out = """#
# The band
# ========
# The meter fills %d px of an %d px band. It used to be 24, because the
# engine drew a peak meter one line of the viewport's font tall and
# nothing else; %%pm takes a height now.
%%Vl(pm_short,30,%d,%s,%d,2)
%%Vt(0)
%%pm(%d)
#
%%Vl(pm_long,30,%d,%s,%d,2)
%%Vt(0)
%%pm(%d)
#
%%Vl(rew,30,%d,240,46,4)
%%Vt(0)
%%al%%<%%< REW
#
%%Vl(ff,30,%d,240,46,4)
%%Vt(0)
%%al%%>%%> FF
#
%%V(280,%d,-30,30,2)
%%Vt(0)
%%ar%%fc %%fb
#
%%V(280,%d,-30,30,2)
%%Vt(0)
%%ar%%?if(%%St(party mode),!=,off)<party|%%?if(%%St(single mode),!=,off)<%%St(single mode)|%%fk kHz>>""" % (
        meter_h, h, y, "240", h, meter_h, y, "-30" if codec else "240", h,
        meter_h,
        y + 18, y + 18, y + 12, y + 42)
    if not codec:
        out = out[:out.index("#\n%V(280,")].rstrip("\n")
    return out


# ------------------------------------------------------- Snappy Animated

# The cover floats, with its own reflection under it, over a blurred copy
# of itself.
#
# Deliberately the same rectangle and the same %Cl size as Snappy V2, and
# that is not tidiness. playback_claim_aa_slot() hands out one slot per
# *distinct* size and there are only SKINNABLE_SCREENS_COUNT of them, so a
# skin asking for a size nothing else asks for claims one of its own; when
# they run out the claim fails, %C goes false, and every art-dependent
# viewport in the skin silently disappears - which is a now playing screen
# that is a black hole from the header to the peak meter. Matching V2 to
# the pixel means these skins share one slot between them.
AX, AY, AS = 30, 150, 420
AH = 420              # square: a cover is square and the inset is 2 px
ART_W, ART_H = 416, 416
# Butted against the cover's lower edge: two pixels lower and the reflection
# floated with a dark seam between it and the cover it is reflecting.
MIRROR_Y, MIRROR_H = AY + AH - 2, 40
BAND_Y = 616
# The sheen sweeps the cover, and stops there. It used to run to y=708,
# over the peak meter, the codec line, the artist and the title - and
# those are static viewports, drawn on a full update and never again, so
# every pass of the sheen took a 26 px bite out of the chrome and nothing
# put it back. That is the whole of "duration, visualiser, bit rate and
# playlist are not showing": they were showing, and then they were eaten.
#
# Granular: the band moves 6 px a frame at the engine's 20 fps, so what the
# eye sees is a glide rather than the 20-40 px hops it used to make. The
# band has soft edges - SHEEN_PROFILE is its opacity from the leading edge
# to the trailing one, one strip each - so there is no hard line to jump.
# After the sweep the counter runs on through SHEEN_REST empty frames: a
# pause, so the sheen reads as a glint and not as a scanner.
SHEEN_MS, SHEEN_STEP = 50, 6
SHEEN_PROFILE = [(6, 2), (6, 4), (6, 7), (8, 10), (6, 7), (6, 4), (6, 2)]
SHEEN_H = sum(h for h, _ in SHEEN_PROFILE)
SHEEN_Y0 = AY + 2
SHEEN_STOPS = (AH - 4 - SHEEN_H) // SHEEN_STEP + 1
SHEEN_REST = 30
# Too clean, as a single pass at one speed every few seconds: it read as a
# scanner. The cycle is four passes instead, each at its own pace and with
# its own rest after it, easing in at the top and out at the bottom and
# stumbling a little on the way (#58). A fixed seed, so the skin a build
# ships is the skin the next build ships.
SHEEN_PASSES = [(1.0, SHEEN_REST), (2.2, 55), (0.8, 20), (3.0, 70)]
SHEEN_SWAY = 18


def sheen_sway(stop):
    """How far the sheen is moved sideways at a stop, either way."""
    return round(SHEEN_SWAY / 2 * math.sin(2 * math.pi * stop / SHEEN_STOPS))


def sheen_schedule():
    """The stop the sheen is at on each frame of the cycle, None at rest."""
    rnd = random.Random(58)
    frames = []
    for speed, rest in SHEEN_PASSES:
        pos = 0.0
        while pos < SHEEN_STOPS:
            frames.append(int(pos))
            ease = 0.5 + math.sin(math.pi * pos / SHEEN_STOPS)
            pos += max(0.25, speed * ease + rnd.uniform(-0.35, 0.35))
        frames += [None] * (rest + rnd.randint(-8, 8))
    return frames


def gate(lines, prefix, cond):
    """Label every plain viewport in `lines` and return the enables that
    show it only when `cond` (a format with one %s for the %Vd) says so."""
    out, enables, n = [], [], 0
    for ln in lines.split("\n"):
        if ln.startswith("%V("):
            label = "%s%d" % (prefix, n)
            n += 1
            ln = "%%Vl(%s,%s" % (label, ln[3:])
            enables.append(cond % ("%%Vd(%s)" % label))
        out.append(ln)
    return "\n".join(out), enables


def animated(radio=False):
    name = "Snappy Radio" if radio else "Snappy Animated"
    o = []
    o.append("""#
#   ____ _  _ ____ ___  ___  _   _   %s
#   [__  |\\ | |__| |__] |__]  \\_/
#   ___] | \\| |  | |    |      |
#
#  %s - Snappy V2, in motion.
#
#  Everything that moves here comes from something this fork added:
#
#  * %%an(frames, period_ms) is a free-running frame counter - the only
#    skin token whose whole content is the passage of time. A skin drawing
#    one is redrawn at 20 fps instead of waiting for the track to do
#    something. It costs nothing while it is not being drawn, so the dial
#    border below is free until the dial is armed.
#  * %%Cb draws the cover scaled to cover the panel, blurred and washed
#    with a gradient from its own colour to the theme's ground - into
#    the LCD *backdrop*, the one surface a later viewport's clear
#    restores rather than wipes. The sharp cover, its shadow and its
#    reflection are composed into it too.
#  * %%Vt(0) makes a viewport clear to that backdrop instead of to a colour,
#    and %%dr takes an opacity - that is how chrome sits on the picture.
#  * %%Cm mirrors the bottom of the cover under itself, fading out.
#  * %%dr with two colours goes through gradient_fillrect.
#
#  * %%Vx moves a viewport's layer without drawing it again: the sheen is
#    one viewport, put somewhere else on each %%an frame; the dial border
#    is two, one segment for the top and bottom and one for the sides.
#    Generated by themes/gen_skins.py; do not hand-edit.
#
%%wd""" % (name.upper().replace("SNAPPY ", ""), name))
    o.append(PRELOAD)
    # Receiving (RX_ENABLES): the receiver view takes the cover, its
    # backdrop, the band and the track; both gives the band to the sender,
    # as on Snappy V2. A radio is not a player a PC plays beside.
    rx = not radio
    mine = "%%?if(%%Bm,!=,2)<%s>" if rx else "%s"
    band_on = "%%?if(%%Bm,=,1)<%s>" if rx else "%s"
    o.append(mine % "%Vd(bg)")
    o.append(mine % "%?C<%Vd(aa)|%Vd(noart)%Vd(noartlabel)>")
    o.append(mine % "%?C<%Vd(mirror)>")
    meter = "%?mp<|%?C<%Vd(pm_short)|%Vd(pm_long)>||%Vd(ff)|%Vd(rew)|>"
    o.append(band_on % meter)
    # The volume bar is a viewport of its own again. It used to be drawn
    # inside the backdrop viewport when there was a cover, because a
    # viewport clears its background and a black box across the top of a
    # blurred cover is exactly what that looks like - there was no
    # transparent viewport in the skin language to put it in. %Vt(0) is
    # that viewport, so the special case is gone and the bar is one thing
    # in one place whether or not the track has artwork.
    o.append("%Vd(volbar)")
    if not radio:
        o.append(mine % "%Vd(plname)")
    if radio:
        # The dot is a mono bitmap, not a drawn rectangle: a viewport whose
        # lines carry neither text nor a bitmap has no lines to render, and
        # the tags in it are never reached. Preloaded here rather than in
        # PRELOAD because this is the only skin that has the file.
        o.insert(2, "%xl(L,dot_wps.bmp)")
        o.append("%?mp<|%Vd(live)||%Vd(live)|%Vd(live)>")

    # Every enable for something that moves goes here, in the default
    # viewport. Placed next to its own viewports it lands inside whichever
    # %Vl was declared last - "locked", hidden while unlocked - and a tag
    # inside a hidden viewport is never evaluated, so the sheen was
    # never switched on at all.
    #
    # There used to be two more: a yellow segment chasing round the cover's
    # edge and a breathing rule under the title. Both are gone (#23) - the
    # cover is the picture, and a light running round it only competed.
    schedule = sheen_schedule()
    frames = len(schedule)
    for f, stop in enumerate(schedule):
        if stop is not None:
            o.append(mine % ("%%?if(%%an(%d,%d),=,%d)<%%Vd(sh)%%Vx(sh,%d,%d)>"
                             % (frames, SHEEN_MS, f + 1, sheen_sway(stop),
                                stop * SHEEN_STEP)))

    if rx:
        o.append(RX_ENABLES)
        rx_slot = len(o)
        o.append("")

    # Its enables come first in what it returns, then its viewports - so it
    # goes last among the enables.
    o += dial_border(30, 26, 138, 18)

    o.append(HEADER)

    # Moving parts are collected here and emitted after the backdrop
    # viewport: viewports draw in file order, and the backdrop viewport's
    # full-update redraw (the cover, on the panel) would otherwise land on
    # top of them.
    moving = []
    moving.append("""#
# The sheen
# =========
# A soft band gliding down the cover, then a pause. The backdrop cannot
# move - it is rendered once into the backdrop buffer and re-rendering it
# every frame would be a 480x800 scale and blur at 20 fps - so the movement
# goes over the top of it instead, which costs a few blended rectangles.
#
# %%Vt(0) and the seventh parameter of %%dr are what make it a sheen
# rather than a bar. The clear restores the backdrop buffer - the cover -
# and each strip is then blended over it at a few percent. Without the
# first the band is a black box eating the cover; without the second it
# is a painted grey stripe. The strips rise and fall in opacity, so the
# band has no edge, and it moves %d px a frame, so it has no jump.
#
# It is one viewport, moved by %%Vx from the default viewport: the strips
# are drawn once, and each frame only puts the same layer somewhere else.
# The sway - the band drifting sideways as it goes down, so it moves
# across the cover as well as down it - is the x of the move. The band is
# narrower than the cover by the whole sway, so it never leaves it.""" % SHEEN_STEP)
    moving.append("#")
    moving.append("%%Vl(sh,%d,%d,%d,%d,-)"
                  % (AX + 2 + SHEEN_SWAY // 2, SHEEN_Y0, ART_W - SHEEN_SWAY,
                     SHEEN_H))
    moving.append("%Vt(0)")
    y = 0
    for h, a in SHEEN_PROFILE:
        moving.append("%%dr(0,%d,-,%d,%s,%s,%d)" % (y, h, INK, INK, a))
        y += h

    o.append("""#
# The backdrop
# ============
# The cover, scaled to cover the whole panel, heavily blurred, pulled
# towards grey, and washed with a gradient that starts in the cover's own
# average colour at the top and sinks into the theme's ground at the
# bottom - the Spotify look. The sharp cover sits on a soft dark shadow so
# its edge never melts into its own blurred copy. %%Cb does all of it (see
# skin_art_fx.c); apps/canvas.c has the blur and the wash.
#
# Labelled and enabled from the default viewport, because the default
# viewport cannot draw: skin_render() sets its refresh mode to zero
# whenever a skin has real viewports after it, so a %%Cb in an unlabelled
# %%V(0,0,-,-,-) is parsed, is reached, and is silently never refreshed.
#
# Nothing here is drawn to the panel. %%Cb composes the blur, the cover
# (%%Cl/%%Cd) and the reflection (%%Cm) into a buffer that becomes the LCD
# backdrop - the one surface a later viewport's clear restores rather than
# wipes, and the whole of what "transparent" means in this engine
# (apps/gui/skin_engine/skin_art_fx.c, skin_layer.c). Every %%Vt(0)
# viewport on this screen clears back to that picture, sharp cover
# included, which is why the sheen can run over the cover.
#
# skin_render() repaints the gaps between viewports from the backdrop on
# every full update while it is live; before it did, the picture showed
# only where some viewport happened to clear.
#
# Things that change on their own stay out: the volume bar is a viewport
# of its own, because composed into the backdrop it would be a stale bar
# repainted only when the cover changes.
#
# Enabled unconditionally rather than behind %%?C. With no cover there is
# no backdrop, and the viewport's own clear to the theme's ground is what
# the screen should show; the veiled viewports fall back to that too.
%%Vl(bg,0,0,-,-,-)
%%Cb(0,0,480,800,40,62)
%%Cl(%d,%d,%d,%d,c,c)
%%Cd
%%Cm(%d,%d,%d,%d,170,0)
#
# Main
# ====
# The cover and its reflection are drawn in the backdrop viewport above.
# These two stay as one-pixel stubs only because the default viewport
# still names them and a %%Vd naming a viewport that does not exist fails
# the parse and drops the user to the failsafe WPS.
%%Vl(aa,%d,%d,1,1,-)
#
%%Vl(mirror,%d,%d,1,1,-)
#
# No cover is not an empty screen. %%C is false for a track with no
# artwork, and with it the backdrop, the cover and the reflection all go -
# so without this the whole middle of the panel is nothing at all.
%%Vl(noart,%d,%d,%d,%d,-)
%%Vt(0)
%%dr(0,0,-,2)
%%dr(0,%d,-,2)
%%dr(0,2,2,%d)
%%dr(%d,2,2,%d)
#
# The label is its own viewport. Rules and text in one viewport fight over
# where the line sits, and the frame came out a fifth of its height with
# the caption stranded below it.
%%Vl(noartlabel,%d,%d,%d,40,2)
%%Vt(0)
%%ac%%s%%?rs<%%rs|%%?id<%%id|%%?ia<%%ia|no cover>>>""" % (AX + 2, AY + 2, ART_W, ART_H,
                              AX + 2, MIRROR_Y, ART_W, MIRROR_H,
                              AX, AY,
                              AX, MIRROR_Y,
                              AX, AY, AS, AH,
                              AH - 2, AH - 4, AS - 2, AH - 4,
                              AX + 10, AY + AH // 2 - 20, AS - 20))
    o += moving
    the_band = band(BAND_Y, 62, 66, codec=not radio)
    if rx:
        the_band, enables = gate(the_band, "bd", band_on)
        o[rx_slot] = "\n".join(enables)
    if radio:
        # A station is not an album and a recording is not a track, and it
        # is not two lines either. "02 Flash FM" above the station name was
        # the file showing through - the file is how the station is made,
        # not a second thing the listener tuned to - so the station has the
        # whole block to itself.
        # No elapsed, no total, no "3 of 52". A radio has no duration you
        # are entitled to know and no queue you are allowed to see; showing
        # them is what made this look like a file player with the file names
        # changed. What is left is the one thing a radio does tell you - and
        # the light beside it that says it is saying it now. It has the
        # codec column's place beside the meter, so the footer it used to be
        # is gone and the station sits in the middle of what is left.
        content = [the_band, """#
# On air
# ------
%%V(280,%d,-30,30,2)
%%Vt(0)
%%ar%%?mp<OFF AIR|ON AIR|PAUSED|ON AIR|ON AIR>
#
# "static" or "dynamic" (%%rd): a folder of recordings, or a station made
# from the library by its station.cfg (#88).
%%V(280,%d,-30,30,2)
%%Vt(0)
%%ar%%rd
#
# The liveness light. Its own viewport so the words stay against the edge,
# and two sublines so it blinks - a red dot that sits still is a dot, one
# that blinks is a transmitter. Off air and paused it is not enabled at
# all, which is the one state where a light saying "live" would be lying.
%%Vl(live,%d,%d,14,14,-)
%%Vt(0)
%%t(0.7)%%Vf(CC2B2B)%%xd(L);%%t(0.7)%%Vf(0C0D0E)%%xd(L)
#
# Station
# -------
%%V(30,%d,-30,58,5)
%%Vt(0)
%%al%%s%%?rs<%%rs|%%?ia<%%ia|radio>>""" % (BAND_Y + 6, BAND_Y + 36,
                                         450 - 6 * 11 - 22, BAND_Y + 13,
                                         BAND_Y + 96)]
    else:
        track, enables = gate("""#
# Track
# -----
%V(30,690,-30,28,2)
%Vt(0)
%s%al%?if(%ig,=,Classical)<%?ic<By %ic - >%ia|%ia>%?id< - %id|>
#
%V(30,718,-30,46,4)
%Vt(0)
%al%s%?it<%it|%fn>
#
# Footer
# ======
%V(30,768,-30,30,2)
%Vt(0)
%al%pc/%pt%ar%pp/%pe""", "tf", mine)
        o[rx_slot] += "\n" + "\n".join(enables)
        content = [the_band, track]

    o += content
    if rx:
        o.append(rx_views(BAND_Y))

    o.append(PLNAME)
    return "\n".join(o) + "\n"


io.open("themes/wps/SnappyV2.wps", "w", newline="\n").write(
    wpsc.compile_file("themes/src/SnappyV2.html"))
io.open("themes/wps/SnappyAnimated.wps", "w", newline="\n").write(animated())
io.open("themes/wps/SnappyRadio.wps", "w",
        newline="\n").write(animated(True))
print("wrote SnappyV2.wps, SnappyAnimated.wps, SnappyRadio.wps")


# bt.bmp: the Bluetooth indicator, %xd(bt,%BT). Four 21x22 frames stacked,
# the Bluetooth rune: grey off, white on, blue connected, and a light grey
# that blinks against the off grey while it starts. Colour, so 24-bit
# on the transparent magenta, not off_on's 1-bit.
def bt_bmp():
    fw, fh = 21, 22
    # The rune as strokes: the stem, then the two arrowheads that cross it
    strokes = [((9, 1), (9, 20)), ((9, 1), (15, 6)), ((15, 6), (4, 15)),
               ((9, 20), (15, 15)), ((15, 15), (4, 6))]
    rows = []
    for colour in ((0x80, 0x80, 0x80), (0xef, 0xeb, 0xe7), (0x33, 0x99, 0xff),
                   (0xb8, 0xb8, 0xb8)):
        f = [[(0xff, 0x00, 0xff)] * fw for _ in range(fh)]
        for (x0, y0), (x1, y1) in strokes:
            n = max(abs(x1 - x0), abs(y1 - y0))
            for i in range(n + 1):
                x = x0 + round((x1 - x0) * i / n)
                y = y0 + round((y1 - y0) * i / n)
                f[y][x] = f[y][x + 1] = f[y][x + 2] = colour   # 3 px wide
        rows += f
    pad = (4 - fw * 3 % 4) % 4
    pix = b"".join(bytes(c for p in r for c in p[::-1]) + b"\0" * pad
                   for r in reversed(rows))
    head = b"BM" + struct.pack("<IHHI", 54 + len(pix), 0, 0, 54)
    head += struct.pack("<IiiHHIIiiII", 40, fw, len(rows), 1, 24, 0,
                        len(pix), 2835, 2835, 0, 0)
    return head + pix


# wired.bmp: %?Bw, the jack playing beside a Bluetooth headset (dual
# output). A speaker in the rune's white, 21x22 like it, so the two sit
# side by side or one under the other.
def wired_bmp():
    fw, fh = 21, 22
    f = [[(0xff, 0x00, 0xff)] * fw for _ in range(fh)]
    ink = (0xef, 0xeb, 0xe7)
    for y in range(8, 14):                      # the magnet
        for x in range(2, 6):
            f[y][x] = ink
    for x in range(6, 12):                      # the cone, widening
        for y in range(11 - (x - 4), 11 + (x - 4)):
            f[y][x] = ink
    for r, (a, b) in ((4, (8, 14)), (7, (6, 16))):   # two sound waves
        for y in range(a, b):
            f[y][13 + r - int(abs(y - 10.5) // 3)] = ink
    pad = (4 - fw * 3 % 4) % 4
    pix = b"".join(bytes(c for p in r for c in p[::-1]) + b"\0" * pad
                   for r in reversed(f))
    head = b"BM" + struct.pack("<IHHI", 54 + len(pix), 0, 0, 54)
    head += struct.pack("<IiiHHIIiiII", 40, fw, fh, 1, 24, 0,
                        len(pix), 2835, 2835, 0, 0)
    return head + pix


# rx.bmp: %?Br, Bluetooth receive. An arrow coming down into a tray, the
# player taking a PC's audio in: grey while Receive Audio waits for a
# sender, the rune's blue while one plays. Two 21x22 frames stacked.
def rx_bmp():
    fw, fh = 21, 22
    rows = []
    for ink in ((0x80, 0x80, 0x80), (0x33, 0x99, 0xff)):
        f = [[(0xff, 0x00, 0xff)] * fw for _ in range(fh)]
        for y in range(1, 13):                  # the stem
            for x in range(9, 12):
                f[y][x] = ink
        for i in range(7):                      # the head, both sides
            for t in range(3):
                f[7 + i][3 + i + t] = ink
                f[7 + i][17 - i - t] = ink
        for x in range(2, 19):                  # the tray
            f[19][x] = f[20][x] = ink
        for y in range(15, 19):
            f[y][2] = f[y][3] = f[y][17] = f[y][18] = ink
        rows += f
    pad = (4 - fw * 3 % 4) % 4
    pix = b"".join(bytes(c for p in r for c in p[::-1]) + b"\0" * pad
                   for r in reversed(rows))
    head = b"BM" + struct.pack("<IHHI", 54 + len(pix), 0, 0, 54)
    head += struct.pack("<IiiHHIIiiII", 40, fw, len(rows), 1, 24, 0,
                        len(pix), 2835, 2835, 0, 0)
    return head + pix


# db.bmp: the database, %?Dd<|%xd(db,1)|%xd(db,2)>. A drum of three discs,
# 21x22 like the rune: white while it builds, amber when it is not ready.
# Nothing is drawn once it is ready.
def db_bmp():
    fw, fh = 21, 22
    rows = []
    for colour in ((0xef, 0xeb, 0xe7), (0xff, 0xa0, 0x30)):
        f = [[(0xff, 0x00, 0xff)] * fw for _ in range(fh)]
        for y in range(fh):
            for x in range(fw):
                dx = (x - 10) / 8.0
                side = x in (2, 3, 17, 18) and 5 <= y <= 17
                rim = False
                for cy, whole in ((5, True), (11, False), (17, False)):
                    d = dx * dx + ((y - cy) / 3.0) ** 2
                    if 0.55 <= d <= 1.05 and (whole or y >= cy):
                        rim = True
                if side or rim:
                    f[y][x] = colour
        rows += f
    pad = (4 - fw * 3 % 4) % 4
    pix = b"".join(bytes(c for p in r for c in p[::-1]) + b"\0" * pad
                   for r in reversed(rows))
    head = b"BM" + struct.pack("<IHHI", 54 + len(pix), 0, 0, 54)
    head += struct.pack("<IiiHHIIiiII", 40, fw, len(rows), 1, 24, 0,
                        len(pix), 2835, 2835, 0, 0)
    return head + pix


# wifi.bmp: the Wi-Fi indicator, %xd(wifi,%WF). Three 21x22 frames stacked,
# a dot and three arcs over it: grey off, white on, the rune's blue once a
# network is joined. The widest arc is 45 degrees either side of straight
# up and no wider than the frame: one cut off at the sides read as squashed.
def wifi_bmp():
    fw, fh = 21, 22
    rows = []
    for colour in ((0x80, 0x80, 0x80), (0xef, 0xeb, 0xe7), (0x33, 0x99, 0xff)):
        f = [[(0xff, 0x00, 0xff)] * fw for _ in range(fh)]
        for y in range(fh):
            for x in range(fw):
                dx, dy = x - 10, 19 - y
                d = math.hypot(dx, dy)
                arc = any(abs(d - r) <= 1.3 for r in (5, 9.5, 14))
                if d <= 2.2 or (arc and dy >= abs(dx) * 0.95):
                    f[y][x] = colour
        rows += f
    pad = (4 - fw * 3 % 4) % 4
    pix = b"".join(bytes(c for p in r for c in p[::-1]) + b"\0" * pad
                   for r in reversed(rows))
    head = b"BM" + struct.pack("<IHHI", 54 + len(pix), 0, 0, 54)
    head += struct.pack("<IiiHHIIiiII", 40, fw, len(rows), 1, 24, 0,
                        len(pix), 2835, 2835, 0, 0)
    return head + pix


# lock.bmp: %?mh, the touch lock. A padlock, 21x22 like the rune, twice:
# in the ink for the status bar, in the ground for the WPS, where it sits
# in the clock's inverted box.
def lock_bmp():
    fw, fh = 21, 22
    rows = []
    for colour in ((0xef, 0xeb, 0xe7), (0x0c, 0x0d, 0x0e)):
        f = [[(0xff, 0x00, 0xff)] * fw for _ in range(fh)]
        for y in range(2, 11):                      # the shackle
            for x in range(fw):
                d = math.hypot(x - 10, max(0, 8 - y))
                if 3.5 <= d <= 6.2 and abs(x - 10) <= 6:
                    f[y][x] = colour
        for y in range(10, 21):                     # the body
            for x in range(3, 18):
                f[y][x] = colour
        for y in range(13, 18):                     # the keyhole
            f[y][10] = (0xff, 0x00, 0xff)
        rows += f
    pad = (4 - fw * 3 % 4) % 4
    pix = b"".join(bytes(c for p in r for c in p[::-1]) + b"\0" * pad
                   for r in reversed(rows))
    head = b"BM" + struct.pack("<IHHI", 54 + len(pix), 0, 0, 54)
    head += struct.pack("<IiiHHIIiiII", 40, fw, len(rows), 1, 24, 0,
                        len(pix), 2835, 2835, 0, 0)
    return head + pix


for skin in ("SnappyV2", "SnappyAnimated", "SnappyRadio"):
    io.open("themes/wps/%s/bt.bmp" % skin, "wb").write(bt_bmp())
    io.open("themes/wps/%s/wired.bmp" % skin, "wb").write(wired_bmp())
    io.open("themes/wps/%s/rx.bmp" % skin, "wb").write(rx_bmp())
    io.open("themes/wps/%s/db.bmp" % skin, "wb").write(db_bmp())
    io.open("themes/wps/%s/wifi.bmp" % skin, "wb").write(wifi_bmp())
    io.open("themes/wps/%s/lock.bmp" % skin, "wb").write(lock_bmp())
print("wrote bt.bmp, wired.bmp, rx.bmp, db.bmp, wifi.bmp, lock.bmp")
