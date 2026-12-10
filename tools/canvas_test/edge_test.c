/* Edge cases for the Rockpocket Canvas engine (apps/canvas.c) that
 * canvas_test.c does not reach: the guard clauses, empty and off-surface
 * rectangles, alpha planes on the destination side, out-of-range layer
 * indices, odd sizes for the blur, negative nine-slice insets and the
 * fourth quadrant of the sine table. Every drawing call lands in a surface
 * with guard margins, so one that writes past its clip fails here rather
 * than corrupting something quietly. Comments name the line each check
 * exists for.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include "canvas.h"

static int tests_run, tests_failed;
static const char *current;

#define CHECK(cond, ...) do {                                           \
    tests_run++;                                                        \
    if (!(cond)) {                                                      \
        tests_failed++;                                                 \
        printf("  FAIL %s: ", current);                                 \
        printf(__VA_ARGS__);                                            \
        printf("\n    at %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
    }                                                                   \
} while (0)

#define TEST(name) do { current = name; } while (0)

#define GUARD 8
#define GUARD_PX 0xBEEF
#define GUARD_A  0x5A

struct ts
{
    struct canvas_surface s;
    canvas_px *base;
    uint8_t *abase;
    int stride, rows;
};

static void ts_make(struct ts *t, int w, int h, bool alpha)
{
    int i;

    t->stride = w + 2 * GUARD;
    t->rows = h + 2 * GUARD;
    t->base = malloc((size_t)t->stride * t->rows * sizeof(canvas_px));
    t->abase = alpha ? malloc((size_t)t->stride * t->rows) : NULL;
    for (i = 0; i < t->stride * t->rows; i++)
        t->base[i] = GUARD_PX;
    if (t->abase)
        memset(t->abase, GUARD_A, (size_t)t->stride * t->rows);
    canvas_surface_init(&t->s, t->base + (size_t)GUARD * t->stride + GUARD,
                        alpha ? t->abase + (size_t)GUARD * t->stride + GUARD
                              : NULL,
                        w, h, t->stride);
}

static void ts_fill(struct ts *t, canvas_px c, uint8_t a)
{
    struct canvas_rect r = { 0, 0, t->s.w, t->s.h };
    if (t->s.alpha)
        canvas_fill_a(&t->s, &r, c, a);
    else
        canvas_fill(&t->s, &r, c);
}

static bool ts_guards(const struct ts *t)
{
    int x, y;
    for (y = 0; y < t->rows; y++)
        for (x = 0; x < t->stride; x++)
        {
            bool inside = y >= GUARD && y < t->rows - GUARD &&
                          x >= GUARD && x < t->stride - GUARD;
            if (inside)
                continue;
            if (t->base[(size_t)y * t->stride + x] != GUARD_PX)
                return false;
            if (t->abase && t->abase[(size_t)y * t->stride + x] != GUARD_A)
                return false;
        }
    return true;
}

static void ts_free(struct ts *t)
{
    free(t->base);
    free(t->abase);
}

static bool all_px(const struct ts *t, canvas_px c)
{
    int x, y;
    for (y = 0; y < t->s.h; y++)
        for (x = 0; x < t->s.w; x++)
            if (*canvas_at(&t->s, x, y) != c)
                return false;
    return true;
}

#define RED   CANVAS_RGB(255, 0, 0)
#define BLUE  CANVAS_RGB(0, 0, 255)
#define WHITE CANVAS_RGB(255, 255, 255)
#define BLACK CANVAS_RGB(0, 0, 0)

/* ---------------------------------------------------------------- */

static void test_rect_edges(void)
{
    struct canvas_rect a = { 0, 0, 10, 10 }, e = { 5, 5, 0, 3 };

    TEST("rects: empty rects have no area and are inside everything");
    CHECK(canvas_rect_area(&e) == 0, "empty area %ld", canvas_rect_area(&e)); /* 69 */
    CHECK(canvas_rect_contains(&a, &e), "an empty rect is in any rect");      /* 113 */
    CHECK(!canvas_rect_contains(&e, &a), "an empty rect contains nothing");   /* 115 */
}

static void test_surface_bytes(void)
{
    TEST("surfaces: bytes needed with and without an alpha plane");
    CHECK(canvas_surface_bytes(10, 4, false) == 10 * 4 * sizeof(canvas_px),
          "opaque size wrong");                                               /* 137 */
    CHECK(canvas_surface_bytes(10, 4, true) == 10 * 4 * (sizeof(canvas_px) + 1),
          "alpha size wrong");
    CHECK(canvas_surface_bytes(0, 4, true) == 0, "empty surface needs nothing");
}

static void test_blit_edges(void)
{
    struct ts d, s, sa;
    int x;

    TEST("blit: a source rect outside the source copies nothing");
    ts_make(&d, 16, 16, true);
    ts_make(&s, 8, 8, false);
    ts_make(&sa, 8, 8, true);
    ts_fill(&d, BLACK, 0);
    ts_fill(&s, RED, 0);
    ts_fill(&sa, BLUE, 77);

    canvas_blit(&d.s, 0, 0, &s.s, &(struct canvas_rect){ 20, 20, 4, 4 });   /* 214, 232 */
    CHECK(all_px(&d, BLACK), "an out-of-source blit drew");

    TEST("blit: an opaque source makes the destination's alpha opaque");
    canvas_blit(&d.s, 2, 2, &s.s, &(struct canvas_rect){ 0, 0, 4, 4 });     /* 246 */
    CHECK(*canvas_at(&d.s, 3, 3) == RED, "blit missed");
    CHECK(*canvas_alpha_at(&d.s, 3, 3) == 0xff, "alpha should be opaque, got %d",
          *canvas_alpha_at(&d.s, 3, 3));
    CHECK(*canvas_alpha_at(&d.s, 6, 6) == 0, "alpha outside the blit changed");

    TEST("blit: an alpha source carries its alpha across");
    canvas_blit(&d.s, 10, 10, &sa.s, &(struct canvas_rect){ 0, 0, 8, 8 });  /* 242-244 */
    for (x = 10; x < 16; x++)
        CHECK(*canvas_alpha_at(&d.s, x, 12) == 77, "alpha at %d not copied", x);
    CHECK(ts_guards(&d), "blit wrote past the destination");

    ts_free(&d); ts_free(&s); ts_free(&sa);
}

static void test_blend_edges(void)
{
    struct ts d, s, sa;

    ts_make(&d, 16, 16, true);
    ts_make(&s, 8, 8, false);
    ts_make(&sa, 8, 8, true);
    ts_fill(&d, BLACK, 0);
    ts_fill(&s, RED, 0);
    ts_fill(&sa, WHITE, 255);

    TEST("blend: zero opacity and an empty clip draw nothing");
    canvas_blend(&d.s, 0, 0, &s.s, &(struct canvas_rect){ 0, 0, 8, 8 }, 0); /* 259 */
    canvas_blend(&d.s, 40, 40, &s.s, &(struct canvas_rect){ 0, 0, 8, 8 }, 255); /* 262 */
    CHECK(all_px(&d, BLACK), "nothing should have been drawn");

    TEST("blend: an opaque source at full opacity is a plain copy");
    canvas_blend(&d.s, 0, 0, &s.s, &(struct canvas_rect){ 0, 0, 4, 4 }, 255); /* 267 */
    CHECK(*canvas_at(&d.s, 1, 1) == RED, "copy path missed");
    CHECK(*canvas_alpha_at(&d.s, 1, 1) == 0xff, "copy path left alpha at %d",
          *canvas_alpha_at(&d.s, 1, 1));

    TEST("blend: into a destination with alpha, coverage accumulates");
    canvas_blend(&d.s, 8, 8, &sa.s, &(struct canvas_rect){ 0, 0, 8, 8 }, 128); /* 293-294 */
    CHECK(*canvas_alpha_at(&d.s, 10, 10) == 128, "half over nothing should be 128, got %d",
          *canvas_alpha_at(&d.s, 10, 10));
    canvas_blend(&d.s, 8, 8, &sa.s, &(struct canvas_rect){ 0, 0, 8, 8 }, 128);
    CHECK(*canvas_alpha_at(&d.s, 10, 10) == 192, "half over half should be 192, got %d",
          *canvas_alpha_at(&d.s, 10, 10));
    CHECK(ts_guards(&d), "blend wrote past the destination");

    ts_free(&d); ts_free(&s); ts_free(&sa);
}

static void test_compositor_edges(void)
{
    struct ts target, layer;
    struct canvas c;
    struct canvas_rect r;
    int i;

    ts_make(&target, 32, 32, false);
    ts_make(&layer, 8, 8, true);
    ts_fill(&target, BLACK, 0);
    ts_fill(&layer, RED, 255);
    canvas_init(&c, &target.s);

    TEST("compositor: the stack refuses a NULL surface and a ninth layer");
    CHECK(canvas_add_layer(&c, NULL, 0, 0, CANVAS_OVER) == -1, "NULL accepted"); /* 323 */
    for (i = 0; i < CANVAS_MAX_LAYERS; i++)
        CHECK(canvas_add_layer(&c, &layer.s, i, i, CANVAS_OVER) == i,
              "layer %d refused", i);
    CHECK(canvas_add_layer(&c, &layer.s, 0, 0, CANVAS_OVER) == -1,
          "a layer past CANVAS_MAX_LAYERS was accepted");
    canvas_composite(&c);
    CHECK(!canvas_has_damage(&c), "composite should clear the damage");

    TEST("compositor: bad indices are ignored, not dereferenced");
    canvas_layer_move(&c, -1, 5, 5);                                          /* 343, 353 */
    canvas_layer_move(&c, CANVAS_MAX_LAYERS, 5, 5);
    canvas_layer_set_opacity(&c, 99, 10);
    canvas_layer_set_visible(&c, -3, false);
    canvas_layer_damage(&c, 42, &(struct canvas_rect){ 0, 0, 4, 4 });          /* 395 */
    canvas_layer_damage_all(&c, -1);                                          /* 409 */
    CHECK(!canvas_has_damage(&c), "a bad index made damage");

    TEST("compositor: moving a layer to where it already is costs nothing");
    canvas_layer_move(&c, 2, 2, 2);
    CHECK(!canvas_has_damage(&c), "a no-op move made damage");

    TEST("compositor: damage_all is the whole target");
    canvas_damage_all(&c);                                                    /* 427-431 */
    r = c.damage;
    CHECK(r.x == 0 && r.y == 0 && r.w == 32 && r.h == 32,
          "damage_all gave %d,%d %dx%d", r.x, r.y, r.w, r.h);
    canvas_composite(&c);
    CHECK(ts_guards(&target), "composite wrote past the target");

    ts_free(&target); ts_free(&layer);
}

static void test_blur_edges(void)
{
    struct ts t;
    canvas_px scratch[4096];
    size_t need;
    int y;

    ts_make(&t, 30, 22, false);   /* neither side a multiple of 4 */
    for (y = 0; y < 22; y++)
        canvas_fill(&t.s, &(struct canvas_rect){ 0, y, 30, 1 },
                    (y & 1) ? WHITE : BLACK);

    TEST("blur: no scratch, or a rect off the surface, is refused");
    CHECK(!canvas_blur(&t.s, &(struct canvas_rect){ 0, 0, 30, 22 }, 8,
                       NULL, 4096), "NULL scratch accepted");                 /* 553 */
    CHECK(!canvas_blur(&t.s, &(struct canvas_rect){ 40, 0, 30, 22 }, 8,
                       scratch, 4096), "off-surface rect accepted");

    TEST("blur: too little scratch is refused");
    need = canvas_blur_scratch_px(30, 22);
    CHECK(!canvas_blur(&t.s, &(struct canvas_rect){ 0, 0, 30, 22 }, 8,
                       scratch, need - 1), "short scratch accepted");         /* 562 */
    CHECK(*canvas_at(&t.s, 0, 1) == WHITE, "a refused blur still drew");

    TEST("blur: sizes that do not divide by 4 blur their ragged edge too");
    CHECK(canvas_blur(&t.s, &(struct canvas_rect){ 0, 0, 30, 22 }, 2,
                      scratch, need), "small radius refused");                /* 578, 584, 597 */
    CHECK(*canvas_at(&t.s, 29, 21) != BLACK && *canvas_at(&t.s, 29, 21) != WHITE,
          "the ragged corner was not blurred");

    TEST("blur: a radius wider than the rect is clamped, not overrun");
    CHECK(canvas_blur(&t.s, &(struct canvas_rect){ 0, 0, 30, 22 }, 400,
                      scratch, need), "huge radius refused");                 /* 512 */
    CHECK(ts_guards(&t), "blur wrote past the surface");

    ts_free(&t);
}

static void test_shape_guards(void)
{
    struct ts t, o;

    ts_make(&t, 24, 24, true);
    ts_make(&o, 24, 24, false);
    ts_fill(&t, BLACK, 0);
    ts_fill(&o, BLACK, 0);

    TEST("shapes: round_rect needs an alpha plane");
    canvas_round_rect(&o.s, &(struct canvas_rect){ 2, 2, 20, 20 }, 4, 255, 0); /* 716 */
    CHECK(all_px(&o, BLACK), "round_rect touched an opaque surface");

    TEST("shapes: a zero stroke is one pixel, a zero shadow radius is one");
    canvas_stroke_round_rect(&t.s, &(struct canvas_rect){ 4, 4, 16, 16 }, 4,
                             0, WHITE, 255);                                  /* 778 */
    CHECK(*canvas_at(&t.s, 12, 4) != BLACK, "a zero stroke drew nothing");
    CHECK(*canvas_at(&t.s, 12, 12) == BLACK, "a stroke filled the middle");
    canvas_shadow(&o.s, &(struct canvas_rect){ 4, 4, 8, 8 }, 2, 0, 0, 0,
                  WHITE, 255);                                                /* 819 */
    CHECK(*canvas_at(&o.s, 8, 8) == WHITE, "a zero-radius shadow drew nothing");

    TEST("shapes: off the surface they draw nothing at all");
    ts_fill(&o, BLACK, 0);
    canvas_shadow(&o.s, &(struct canvas_rect){ 100, 100, 8, 8 }, 2, 3, 0, 0,
                  WHITE, 255);                                                /* 830 */
    canvas_gradient(&o.s, &(struct canvas_rect){ -50, 0, 10, 10 }, RED, BLUE,
                    false, false);                                            /* 885 */
    CHECK(canvas_average(&o.s, &(struct canvas_rect){ 30, 30, 4, 4 }) == 0,
          "average of nothing should be 0");                                  /* 925 */
    canvas_wash(&o.s, &(struct canvas_rect){ 0, 40, 24, 4 }, RED, BLUE,
                255, 255, 0);                                                 /* 958 */
    CHECK(all_px(&o, BLACK), "an off-surface effect drew");

    TEST("shapes: a negative rect origin is clipped, not shifted out of range");
    canvas_fill_round_rect(&o.s, &(struct canvas_rect){ -20, -20, 30, 30 }, 6,
                           WHITE, 255);
    CHECK(*canvas_at(&o.s, 0, 0) == WHITE, "the visible corner was not filled");
    CHECK(*canvas_at(&o.s, 20, 20) == BLACK, "fill ran past the rect");
    CHECK(ts_guards(&o) && ts_guards(&t), "shapes wrote past the surface");

    ts_free(&t); ts_free(&o);
}

static void test_one_pixel_spans(void)
{
    struct ts t;

    ts_make(&t, 8, 8, false);
    ts_fill(&t, BLACK, 0);

    TEST("gradient and wash: a one-pixel span is the start colour, no divide by zero");
    canvas_gradient(&t.s, &(struct canvas_rect){ 3, 0, 1, 8 }, RED, BLUE,
                    false, false);                                            /* 889 */
    CHECK(*canvas_at(&t.s, 3, 5) == RED, "one column gradient is not the start");
    canvas_wash(&t.s, &(struct canvas_rect){ 0, 6, 8, 1 }, WHITE, WHITE,
                255, 255, 0);                                                 /* 964 */
    CHECK(*canvas_at(&t.s, 0, 6) != BLACK, "one row wash drew nothing");
    CHECK(ts_guards(&t), "wrote past the surface");

    ts_free(&t);
}

static void test_9slice_edges(void)
{
    struct ts d, s;

    ts_make(&d, 32, 32, false);
    ts_make(&s, 12, 12, false);
    ts_fill(&d, BLACK, 0);
    ts_fill(&s, RED, 0);

    TEST("9slice: insets bigger than the destination draw nothing");
    canvas_9slice(&d.s, &(struct canvas_rect){ 0, 0, 6, 6 }, &s.s, 4, 4, 4, 4); /* 1054 */
    CHECK(all_px(&d, BLACK), "an impossible 9-slice drew");

    TEST("9slice: zero insets skip the corner and edge pieces");
    canvas_9slice(&d.s, &(struct canvas_rect){ 0, 0, 16, 16 }, &s.s, 0, 0, 0, 0); /* 1019 */
    CHECK(*canvas_at(&d.s, 8, 8) == RED && *canvas_at(&d.s, 0, 0) == RED,
          "a zero-inset 9-slice is a plain stretch");

    TEST("9slice: off the destination draws nothing");
    ts_fill(&d, BLACK, 0);
    canvas_9slice(&d.s, &(struct canvas_rect){ 100, 0, 16, 16 }, &s.s, 2, 2, 2, 2); /* 1021 */
    CHECK(all_px(&d, BLACK), "off-surface 9-slice drew");

    TEST("9slice: negative insets read nothing outside the source");
    canvas_9slice(&d.s, &(struct canvas_rect){ 0, 0, 20, 20 }, &s.s, -3, -3, 6, 6); /* 1029, 1037 */
    canvas_9slice(&d.s, &(struct canvas_rect){ 0, 0, 20, 20 }, &s.s, 6, 6, -3, -3);
    CHECK(ts_guards(&d) && ts_guards(&s), "9-slice touched a guard");

    ts_free(&d); ts_free(&s);
}

static void test_reflect_edges(void)
{
    struct ts d, s;

    ts_make(&d, 16, 16, false);
    ts_make(&s, 8, 8, false);
    ts_fill(&d, BLACK, 0);
    ts_fill(&s, WHITE, 0);

    TEST("reflect: a source rect outside the source reflects nothing");
    canvas_reflect(&d.s, 0, 0, &s.s, &(struct canvas_rect){ 9, 9, 4, 4 }, 4,
                   255, 0);                                                   /* 1108 */
    CHECK(all_px(&d, BLACK), "reflected nothing into something");

    TEST("reflect: taller than the source is clamped; off-target rows and columns skipped");
    canvas_reflect(&d.s, -4, 12, &s.s, &(struct canvas_rect){ 0, 0, 8, 8 }, 40,
                   255, 255);                                                 /* 1111, 1122, 1131 */
    CHECK(*canvas_at(&d.s, 0, 12) == WHITE && *canvas_at(&d.s, 3, 15) == WHITE,
          "the visible part was not reflected");
    CHECK(*canvas_at(&d.s, 4, 12) == BLACK, "reflected past the source width");
    CHECK(ts_guards(&d), "reflect wrote past the destination");

    ts_free(&d); ts_free(&s);
}

static void test_vinyl_edges(void)
{
    struct ts d;
    canvas_px a, b;

    ts_make(&d, 64, 64, false);
    ts_fill(&d, BLACK, 0);

    TEST("vinyl: no radius draws nothing");
    canvas_vinyl(&d.s, 32, 32, 0, 0, NULL, 30, RED, BLACK);                   /* 1182 */
    CHECK(all_px(&d, BLACK), "a zero-radius record drew");

    TEST("vinyl: the label size clamps both ways");
    canvas_vinyl(&d.s, 32, 32, 30, 0, NULL, -5, RED, BLACK);                  /* 1184 */
    a = *canvas_at(&d.s, 32, 22);
    canvas_vinyl(&d.s, 32, 32, 30, 0, NULL, 500, RED, BLACK);                 /* 1186 */
    b = *canvas_at(&d.s, 32, 22);
    CHECK(a != b, "no label and the largest label look the same");

    TEST("vinyl: the fourth quadrant turns it, like the other three");
    canvas_vinyl(&d.s, 32, 32, 30, 315, NULL, 50, RED, BLACK);                /* 1164 */
    a = *canvas_at(&d.s, 36, 32);
    canvas_vinyl(&d.s, 32, 32, 30, 45, NULL, 50, RED, BLACK);
    b = *canvas_at(&d.s, 36, 32);
    canvas_vinyl(&d.s, 32, 32, 30, -45, NULL, 50, RED, BLACK);
    CHECK(*canvas_at(&d.s, 36, 32) == a, "-45 and 315 degrees differ");
    (void)b;
    CHECK(ts_guards(&d), "vinyl wrote past the surface");

    ts_free(&d);
}

static void test_coverage_edges(void)
{
    struct ts d;
    uint8_t cov[16];

    ts_make(&d, 8, 8, true);
    ts_fill(&d, BLACK, 0);
    memset(cov, 255, sizeof(cov));

    TEST("coverage: entirely off the surface blends nothing");
    canvas_blend_coverage(&d.s, -10, 0, cov, 4, 4, 4, WHITE, false);          /* 1311 */
    canvas_blend_coverage(&d.s, 0, 20, cov, 4, 4, 4, WHITE, false);
    CHECK(all_px(&d, BLACK), "off-surface text drew");

    TEST("coverage: text on a layer writes the layer's alpha too");
    canvas_blend_coverage(&d.s, 2, 2, cov, 4, 4, 4, WHITE, false);            /* 1332-1333 */
    CHECK(*canvas_at(&d.s, 3, 3) == WHITE, "text missed");
    CHECK(*canvas_alpha_at(&d.s, 3, 3) == 255, "text left the alpha at %d",
          *canvas_alpha_at(&d.s, 3, 3));
    CHECK(*canvas_alpha_at(&d.s, 7, 7) == 0, "alpha outside the text changed");
    CHECK(ts_guards(&d), "coverage wrote past the surface");

    ts_free(&d);
}

int main(void)
{
    printf("Rockpocket Canvas edge cases\n");

    test_rect_edges();
    test_surface_bytes();
    test_blit_edges();
    test_blend_edges();
    test_compositor_edges();
    test_blur_edges();
    test_shape_guards();
    test_one_pixel_spans();
    test_9slice_edges();
    test_reflect_edges();
    test_vinyl_edges();
    test_coverage_edges();

    printf("\n%d checks, %d failed\n", tests_run, tests_failed);
    return tests_failed ? 1 : 0;
}
