/***************************************************************************
 * Edge cases for the Rockpocket Stick engine that stick_test.c does not
 * reach: the config validator's every fallback, the name table, the guard
 * clauses, a dial turned the other way, a hold that slides home, and the
 * engine under a stalled or backward clock. Each test names the line of
 * apps/stick.c it exists for, so a coverage report that shows one red
 * again points straight back here.
 *
 *   make test          runs stick_test, then this
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 ****************************************************************************/

#include "stick.h"

#include <stdio.h>
#include <string.h>
#include <math.h>

#define LCD_W 480
#define LCD_H 800

static int tests_run, tests_failed;

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            printf("  FAIL %s:%d  ", __func__, __LINE__);                    \
            printf(__VA_ARGS__);                                             \
            printf("\n");                                                    \
            tests_failed++;                                                  \
        }                                                                    \
    } while (0)

static void begin_test(const char *name)
{
    tests_run++;
    printf("- %s\n", name);
}

/* The same rig as stick_test.c, cut down to what these tests read. */
struct rig
{
    struct stick_config cfg;
    struct stick_state  st;
    long now;
    int  fires, last_fire, dial_total, drops, hold_ends, last_hold_end;
};

static void rig_init(struct rig *r)
{
    memset(r, 0, sizeof(*r));
    stick_config_default(&r->cfg, LCD_W, LCD_H);
    stick_reset(&r->st, &r->cfg);
    r->now = 1000;
}

static void ev(struct rig *r, int type, int x, int y, long dt)
{
    struct stick_output out;
    r->now += dt;
    stick_process(&r->st, type, x, y, r->now, &out);
    if (out.hold_end != STICK_BIND_NONE)
    {
        r->hold_ends++;
        r->last_hold_end = out.hold_end;
    }
    if (out.action == STICK_ACT_FIRE)
    {
        r->fires++;
        r->last_fire = out.binding;
    }
    else if (out.action == STICK_ACT_DIAL)
        r->dial_total += out.dial_steps;
    else if (out.action == STICK_ACT_DROP)
        r->drops++;
}

static void down(struct rig *r, int x, int y) { ev(r, STICK_TOUCH_PRESS, x, y, 0); }
static void move(struct rig *r, int x, int y) { ev(r, STICK_TOUCH_CONTACT, x, y, 40); }
static void up(struct rig *r, int x, int y)   { ev(r, STICK_TOUCH_RELEASE, x, y, 40); }

static void hold(struct rig *r, int x, int y, int ms)
{
    int t;
    for (t = 0; t < ms; t += 40)
        move(r, x, y);
}

/* ------------------------------------------------------------- names */

static void test_binding_names_round_trip(void)
{
    int i;
    begin_test("names: every binding survives name -> number -> name");

    for (i = 0; i < STICK_BIND_COUNT; i++)
        CHECK(stick_binding_from_name(stick_binding_name(i)) == i,
              "binding %d (%s) did not round-trip", i, stick_binding_name(i));

    /* stick_binding_name: out of range either way is "none" (line 201) */
    CHECK(!strcmp(stick_binding_name(-1), "none"), "-1 should read none");
    CHECK(!strcmp(stick_binding_name(STICK_BIND_COUNT), "none"),
          "COUNT should read none");

    /* stick_binding_from_name: NULL (209), a prefix, an extension and an
     * unknown word (213) - stick_streq has to tell all three apart. */
    CHECK(stick_binding_from_name(NULL) == STICK_BIND_NONE, "NULL is none");
    CHECK(stick_binding_from_name("scroll") == -1, "a prefix must not match");
    CHECK(stick_binding_from_name("selectX") == -1, "an extension must not match");
    CHECK(stick_binding_from_name("") == -1, "empty must not match");
    CHECK(stick_binding_from_name("Select") == -1, "names are case-sensitive");
}

/* ------------------------------------------------------------- zones */

static void test_zone_guards(void)
{
    struct stick_zone z = { 0 };
    begin_test("zones: no zone and an unknown shape contain nothing");

    CHECK(!stick_zone_contains(NULL, 0, 0), "NULL zone contains a point");  /* 150 */
    z.shape = 7; z.c = 100; z.d = 100;
    CHECK(!stick_zone_contains(&z, 10, 10), "unknown shape contains a point"); /* 162 */
    z.shape = STICK_SHAPE_NONE;
    CHECK(!stick_zone_contains(&z, 10, 10), "NONE contains a point");
}

static void test_sector_with_no_sectors(void)
{
    struct stick_config cfg;
    begin_test("sectors: zero sectors means no sector, not sector 0");

    stick_config_default(&cfg, LCD_W, LCD_H);
    cfg.sectors = 0;
    CHECK(stick_sector_at(&cfg, 0, -50) == -1, "N=0 should give -1");   /* 584 */
}

/* ---------------------------------------------------------- validate */

/* Each case breaks one field of a default config, validates it, and
 * checks that the field fell back and the result says so. */
#define BROKEN(field, bad, expect) do {                                     \
    struct stick_config c_;                                                 \
    stick_config_default(&c_, LCD_W, LCD_H);                                \
    c_.field = (bad);                                                       \
    CHECK(!stick_config_validate(&c_, LCD_W, LCD_H),                        \
          #field " = " #bad " was not reported");                           \
    CHECK(c_.field == (expect), #field " = " #bad " became %ld, not %ld",   \
          (long)c_.field, (long)(expect));                                  \
} while (0)

static void test_validate_every_fallback(void)
{
    struct stick_config def, c;
    int i;
    begin_test("validate: every out-of-range field falls back and is reported");

    stick_config_default(&def, LCD_W, LCD_H);
    CHECK(stick_config_validate(&def, LCD_W, LCD_H), "the default must validate");

    BROKEN(rotation, 360, 0);
    BROKEN(rotation, 725, 5);
    BROKEN(bind[3], STICK_BIND_COUNT, STICK_BIND_NONE);
    BROKEN(hold[5], 200, STICK_BIND_NONE);
    BROKEN(centre, STICK_BIND_COUNT, STICK_BIND_NONE);
    BROKEN(dial, STICK_DIAL_CHAR + 1, STICK_DIAL_OFF);
    BROKEN(deg_per_detent, 61, def.deg_per_detent);
    BROKEN(arm_ms, 401, def.arm_ms);
    BROKEN(hold_ms, def.arm_ms - 1, def.hold_ms);
    BROKEN(hold_ms, 2001, def.hold_ms);
    BROKEN(repeat_delay_ms, 2001, def.repeat_delay_ms);
    BROKEN(scroll_px, 3, def.scroll_px);
    BROKEN(scroll_px, LCD_H + 1, def.scroll_px);
    BROKEN(accel_v0, 0, def.accel_v0);
    BROKEN(accel_max_q8, 255, def.accel_max_q8);
    BROKEN(accel_max_q8, 64 * 256 + 1, def.accel_max_q8);
    BROKEN(dial_arm_ms, 299, def.dial_arm_ms);
    BROKEN(dial_arm_ms, 10001, def.dial_arm_ms);
    BROKEN(scroll_reverse_px, -1, def.scroll_reverse_px);
    BROKEN(scroll_reverse_px, LCD_H + 1, def.scroll_reverse_px);
    BROKEN(sector_hyst_deg, 46, def.sector_hyst_deg);
    BROKEN(dial_min_px, 0, def.dial_min_px);
    BROKEN(dial_min_px, LCD_W + 1, def.dial_min_px);
    BROKEN(dial_max_px, LCD_W + 1, def.dial_max_px);
    BROKEN(tap_slop_px, 0, def.tap_slop_px);
    BROKEN(edge_px, -1, def.edge_px);
    BROKEN(edge_px, LCD_W / 3 + 1, def.edge_px);
    BROKEN(edge_travel_px, 7, def.edge_travel_px);
    BROKEN(edge_travel_px, LCD_W + 1, def.edge_travel_px);
    BROKEN(edge_left, STICK_BIND_COUNT, STICK_BIND_NONE);
    BROKEN(edge_right, STICK_BIND_COUNT, STICK_BIND_NONE);
    BROKEN(sustain_ms, 149, def.sustain_ms);
    BROKEN(sustain_ms, 5001, def.sustain_ms);
    BROKEN(sustain_slop_px, -1, def.sustain_slop_px);
    BROKEN(sustain_slop_px, LCD_H / 8 + 1, def.sustain_slop_px);
    BROKEN(sustain_edge_px, -1, def.sustain_edge_px);
    BROKEN(sustain_edge_px, LCD_H / 4 + 1, def.sustain_edge_px);
    BROKEN(sustain_v0, 0, def.sustain_v0);
    BROKEN(sustain_vmax, 401, def.sustain_vmax);
    BROKEN(sustain_ramp_ms, 99, def.sustain_ramp_ms);
    BROKEN(sustain_ramp_ms, 20001, def.sustain_ramp_ms);
    BROKEN(coast_min_px_s, -1, def.coast_min_px_s);
    BROKEN(coast_min_px_s, 4 * LCD_H + 1, def.coast_min_px_s);
    BROKEN(decel_a0, 0, def.decel_a0);
    BROKEN(decel_a1, -1, def.decel_a1);

    /* Zero sustain is the honest "off" and must pass untouched. */
    stick_config_default(&c, LCD_W, LCD_H);
    c.sustain_ms = 0;
    CHECK(stick_config_validate(&c, LCD_W, LCD_H) && c.sustain_ms == 0,
          "sustain 0 is off, not an error");

    /* A broken work zone becomes the arm zone (line 376). */
    stick_config_default(&c, LCD_W, LCD_H);
    c.work.shape = STICK_SHAPE_CIRCLE;
    c.work.c = 0;
    CHECK(!stick_config_validate(&c, LCD_W, LCD_H), "bad work not reported");
    CHECK(!memcmp(&c.work, &c.arm, sizeof(c.work)), "work should become arm");

    /* An unknown zone shape is not sane (line 323). */
    stick_config_default(&c, LCD_W, LCD_H);
    c.arm.shape = 9;
    CHECK(!stick_config_validate(&c, LCD_W, LCD_H), "unknown arm shape passed");
    CHECK(c.arm.shape == def.arm.shape, "arm should fall back");

    /* Too many dead zones are cut to the maximum (381), and the first
     * insane one ends the list (386-390). */
    stick_config_default(&c, LCD_W, LCD_H);
    c.n_dead = STICK_MAX_DEAD + 3;
    for (i = 0; i < STICK_MAX_DEAD; i++)
    {
        c.dead[i].shape = STICK_SHAPE_BOX;
        c.dead[i].a = 0; c.dead[i].b = 0; c.dead[i].c = 10; c.dead[i].d = 10;
    }
    CHECK(!stick_config_validate(&c, LCD_W, LCD_H), "n_dead overflow passed");
    CHECK(c.n_dead == STICK_MAX_DEAD, "n_dead should clamp, got %d", c.n_dead);
    c.dead[2].c = 0;
    CHECK(!stick_config_validate(&c, LCD_W, LCD_H), "insane dead zone passed");
    CHECK(c.n_dead == 2, "the list should end at the bad zone, got %d", c.n_dead);

    /* dial_max not above dial_min, with dial_min also above the default
     * max: both have to come back (lines 494-500). */
    stick_config_default(&c, LCD_W, LCD_H);
    c.dial_min_px = def.dial_max_px + 10;
    c.dial_max_px = def.dial_max_px + 5;
    CHECK(!stick_config_validate(&c, LCD_W, LCD_H), "max <= min passed");
    CHECK(c.dial_max_px == def.dial_max_px && c.dial_min_px == def.dial_min_px,
          "dial radii should both fall back: %d..%d", c.dial_min_px, c.dial_max_px);

    /* travel not above the detent radius, with the detent radius also
     * above the default travel (504-510). */
    stick_config_default(&c, LCD_W, LCD_H);
    c.detent_px = def.travel_px + 10;
    c.travel_px = def.travel_px + 5;
    CHECK(!stick_config_validate(&c, LCD_W, LCD_H), "travel <= detent passed");
    CHECK(c.travel_px == def.travel_px && c.detent_px == def.detent_px,
          "travel and detent should both fall back: %d, %d",
          c.travel_px, c.detent_px);

    /* detent_px out of the panel (line 408). */
    stick_config_default(&c, LCD_W, LCD_H);
    c.detent_px = 0;
    CHECK(!stick_config_validate(&c, LCD_W, LCD_H), "detent 0 passed");
    CHECK(c.detent_px == def.detent_px, "detent should fall back");
}

static void test_scroll_speed_clamps(void)
{
    begin_test("scroll speed: absurd settings clamp to the 6..600 px range");

    CHECK(stick_scroll_px_for_speed(1000) == 6, "very fast should clamp to 6, got %d",
          stick_scroll_px_for_speed(1000));                              /* 310 */
    CHECK(stick_scroll_px_for_speed(-1000) == 600, "very slow should clamp to 600, got %d",
          stick_scroll_px_for_speed(-1000));                             /* 312 */
}

static void test_inert_with_a_binding(void)
{
    struct stick_config cfg;
    int i;
    begin_test("inert: one bound sector is enough to be live");

    stick_config_default(&cfg, LCD_W, LCD_H);
    cfg.dial = STICK_DIAL_OFF;
    cfg.centre = STICK_BIND_NONE;
    for (i = 0; i < STICK_MAX_SECTORS; i++)
        cfg.bind[i] = cfg.hold[i] = STICK_BIND_NONE;
    CHECK(stick_config_is_inert(&cfg), "an all-none table is inert");
    cfg.hold[2] = STICK_BIND_STOP;
    CHECK(!stick_config_is_inert(&cfg), "a hold binding makes it live"); /* 571 */
}

/* -------------------------------------------------------------- engine */

static void test_process_without_state(void)
{
    struct stick_output out;
    struct stick_state st;
    begin_test("engine: no state, or no config, does nothing and does not crash");

    memset(&out, 0x55, sizeof(out));
    stick_process(NULL, STICK_TOUCH_PRESS, 10, 10, 0, &out);            /* 1405 */
    CHECK(out.action == STICK_ACT_NONE, "NULL state should give no action");

    memset(&st, 0, sizeof(st));
    stick_process(&st, STICK_TOUCH_PRESS, 10, 10, 0, &out);
    CHECK(out.action == STICK_ACT_NONE, "no config should give no action");
}

static void test_second_press_in_dead_zone_is_dropped(void)
{
    struct rig r;
    begin_test("engine: a second press during a dead-zone press is dropped too");
    rig_init(&r);
    r.cfg.n_dead = 1;
    r.cfg.dead[0].shape = STICK_SHAPE_BOX;
    r.cfg.dead[0].a = 100; r.cfg.dead[0].b = 100;
    r.cfg.dead[0].c = 100; r.cfg.dead[0].d = 100;
    stick_reset(&r.st, &r.cfg);

    down(&r, 150, 150);
    CHECK(stick_phase(&r.st) == STICK_PHASE_DEAD, "the press should be DEAD");
    down(&r, 240, 400);                                                 /* 1457 */
    CHECK(r.drops == 2, "both presses should be dropped, got %d", r.drops);
    up(&r, 240, 400);
    CHECK(r.fires == 0, "a dead gesture fired %d bindings", r.fires);
}

static void test_clock_going_backwards(void)
{
    struct rig r;
    begin_test("engine: a clock that goes backwards counts as no time, not negative time");
    rig_init(&r);
    r.cfg.bind[0] = STICK_BIND_VOL_UP;
    stick_reset(&r.st, &r.cfg);

    down(&r, 240, 400);
    hold(&r, 240, 400, 200);
    move(&r, 240, 400 - (STICK_DEF_TRAVEL_PX + 20));
    ev(&r, STICK_TOUCH_CONTACT, 240, 400 - (STICK_DEF_TRAVEL_PX + 20), -5000); /* 1476 */
    CHECK(stick_phase(&r.st) != STICK_PHASE_IDLE, "the gesture should still be live");
    CHECK(r.fires == 0, "time going backwards fired %d repeats", r.fires);
    up(&r, 240, 400 - (STICK_DEF_TRAVEL_PX + 20));
}

static void test_repeat_backlog_after_a_stall(void)
{
    struct rig r;
    int i;
    begin_test("repeat: a stalled UI thread gets one repeat per tick, not a burst");
    rig_init(&r);
    r.cfg.bind[0] = STICK_BIND_VOL_UP;
    stick_reset(&r.st, &r.cfg);

    down(&r, 240, 400);
    hold(&r, 240, 400, 200);
    move(&r, 240, 400 - (STICK_DEF_TRAVEL_PX + 20));
    hold(&r, 240, 400 - (STICK_DEF_TRAVEL_PX + 20), STICK_DEF_REPEAT_MS + 40);
    r.fires = 0;
    /* 300 ms ticks: each is cut to 100 ms of repeat, which at full
     * deflection is 1.6 repeats owed - more than one per tick (1203). */
    for (i = 0; i < 10; i++)
        ev(&r, STICK_TOUCH_CONTACT, 240, 400 - (STICK_DEF_TRAVEL_PX + 20), 300);
    CHECK(r.fires <= 10, "more than one repeat per tick: %d in 10", r.fires);
    CHECK(r.fires >= 9, "a stall should still repeat every tick: %d in 10", r.fires);
    CHECK(r.st.repeat_acc <= 256, "the backlog was not capped: %ld",
          (long)r.st.repeat_acc);
    up(&r, 240, 400 - (STICK_DEF_TRAVEL_PX + 20));
}

static void test_hold_ends_when_the_thumb_comes_home(void)
{
    struct rig r;
    begin_test("hold: a fired hold ends when the thumb slides back to the centre");
    rig_init(&r);
    r.cfg.sectors = 4;
    r.cfg.bind[1] = STICK_BIND_NEXT;
    r.cfg.hold[1] = STICK_BIND_SEEK_FWD;
    r.cfg.centre = STICK_BIND_NONE;
    stick_reset(&r.st, &r.cfg);

    down(&r, 240, 500);
    hold(&r, 240, 500, 160);
    move(&r, 340, 500);
    hold(&r, 340, 500, 700);
    CHECK(r.last_fire == STICK_BIND_SEEK_FWD, "the hold should have fired");
    move(&r, 242, 500);                       /* home, without lifting */ /* 723 */
    CHECK(r.hold_ends == 1 && r.last_hold_end == STICK_BIND_SEEK_FWD,
          "coming home should end the seek: %d ends, last %d",
          r.hold_ends, r.last_hold_end);
    up(&r, 242, 500);
    CHECK(r.hold_ends == 1, "the release ended it a second time");
}

/* spin() from stick_test.c, about the dial_config() centre. */
static void dial_rig(struct rig *r)
{
    rig_init(r);
    r->cfg.dial = STICK_DIAL_VOLUME;
    r->cfg.dial_on_hold = 0;
    r->cfg.deg_per_detent = 14;
    r->cfg.arm.shape = STICK_SHAPE_CIRCLE;
    r->cfg.arm.a = 240; r->cfg.arm.b = 600; r->cfg.arm.c = 150;
    r->cfg.work.shape = STICK_SHAPE_CIRCLE;
    r->cfg.work.a = 240; r->cfg.work.b = 600; r->cfg.work.c = 220;
    stick_reset(&r->st, &r->cfg);
}

static void spin(struct rig *r, double from_deg, double degrees, int radius)
{
    double a;
    double step = degrees > 0 ? 2.0 : -2.0;
    for (a = 0; fabs(a) < fabs(degrees); a += step)
    {
        double d = (from_deg + a) * M_PI / 180.0;
        move(r, 240 + (int)(radius * sin(d)), 600 - (int)(radius * cos(d)));
    }
}

static void test_dial_turns_both_ways(void)
{
    struct rig r;
    int cw;
    begin_test("dial: anticlockwise is negative detents, across north and back");

    dial_rig(&r);
    down(&r, 240, 500);
    hold(&r, 240, 500, 200);
    spin(&r, 0, 140, 100);
    cw = r.dial_total;
    up(&r, 240, 500);

    /* The same sweep the other way, starting just east of north so it
     * crosses 0/360 on the second sample (lines 1259, 1275-1276). */
    dial_rig(&r);
    down(&r, 240 + 3, 500);
    hold(&r, 240 + 3, 500, 200);
    spin(&r, 2, -140, 100);
    up(&r, 240, 500);

    CHECK(cw >= 8, "clockwise should be about +10, got %d", cw);
    CHECK(r.dial_total <= -8, "anticlockwise should be about -10, got %d",
          r.dial_total);
    CHECK(r.dial_total + cw >= -2 && r.dial_total + cw <= 2,
          "the two directions should be mirror images: %+d vs %+d",
          cw, r.dial_total);
}

static void test_sustain_ramp_tops_out(void)
{
    struct rig r;
    int y = 500 - (STICK_DEF_TRAVEL_PX + 20);
    int before, late;
    begin_test("sustain: past the ramp the rate stays at vmax, it does not grow");
    rig_init(&r);

    down(&r, 240, 500);
    hold(&r, 240, 500, 200);
    move(&r, 240, 500 - 30); move(&r, 240, 500 - 60); move(&r, 240, y);
    hold(&r, 240, y, STICK_DEF_SUSTAIN_MS + STICK_DEF_SUSTAIN_RAMP_MS + 500);
    before = r.fires;
    hold(&r, 240, y, 2000);                                             /* 1046 */
    late = r.fires - before;
    up(&r, 240, y);

    /* vmax is 90 rows/s; 2 s is 180 rows, a fire per tick at most. */
    CHECK(late > 0, "a parked thumb past the ramp stopped scrolling");
    CHECK(late <= 2000 / 40 + 1, "more than a fire per tick: %d", late);
}

static void test_effective_step_floor(void)
{
    struct stick_config cfg;
    struct stick_state st;
    begin_test("scroll: the effective step never goes below its floor");

    stick_config_default(&cfg, LCD_W, LCD_H);
    cfg.scroll_px = 4;
    cfg.accel_max_q8 = 64 * 256;
    stick_reset(&st, &cfg);
    st.vel_px_s = 100000;
    CHECK(stick_effective_scroll_px(&st) == STICK_MIN_EFF_STEP_PX,     /* 811 */
          "step went below the floor: %d", stick_effective_scroll_px(&st));
    st.vel_px_s = -100000;
    CHECK(stick_effective_scroll_px(&st) == STICK_MIN_EFF_STEP_PX,
          "a fast upward thumb is just as fast: %d",
          stick_effective_scroll_px(&st));
}

int main(void)
{
    printf("Rockpocket Stick edge cases\n\n");

    test_binding_names_round_trip();
    test_zone_guards();
    test_sector_with_no_sectors();
    test_validate_every_fallback();
    test_scroll_speed_clamps();
    test_inert_with_a_binding();
    test_process_without_state();
    test_second_press_in_dead_zone_is_dropped();
    test_clock_going_backwards();
    test_repeat_backlog_after_a_stall();
    test_hold_ends_when_the_thumb_comes_home();
    test_dial_turns_both_ways();
    test_sustain_ramp_tops_out();
    test_effective_step_floor();

    printf("\n%d tests, %d failures\n", tests_run, tests_failed);
    return tests_failed ? 1 : 0;
}
