/* Host tests for firmware/target/hosted/pcm-mirror-sync.h - what keeps the
 * jack in step with a Bluetooth headset.
 *
 * Two queues drain on clocks of their own. The headset's is topped up a
 * period at a time by a poll that comes when it likes, as the pump on the
 * R1 does, and its delay reading is noisy, as bluealsa's is. What is
 * checked is the truth the controller never sees: how far apart the two
 * outputs really are.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "pcm-mirror-sync.h"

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

struct rig
{
    struct mirror_sync sync;
    long rate, period;
    double bt, jack;        /* frames really queued */
    double latency;         /* after the headset's queue: codec, radio */
    double bt_ppm, jack_ppm;
    double noise_ms;        /* +- on each reading of the headset's delay */
    int trim_ms;
    double t;
    double lowest;          /* the least the jack ever held */
    long moved, nudged;     /* frames added or left out, each way */
};

static double noise(double ms)
{
    return ms * (2.0 * rand() / RAND_MAX - 1.0);
}

static double off_ms(const struct rig *r)
{
    double want = r->bt + r->latency + r->trim_ms * (double)r->rate / 1000;
    return (r->jack - want) * 1000 / r->rate;
}

static void rig_init(struct rig *r, long rate, long period, int trim_ms)
{
    struct rig zero = { .rate = rate, .period = period, .trim_ms = trim_ms,
                        .latency = rate * 0.12, .noise_ms = 8, .lowest = 1e9 };
    *r = zero;
    srand(1);
    r->bt = 4 * period;
    r->jack = 0;
    mirror_sync_start(&r->sync, r->bt + r->latency, period,
                      (long)trim_ms * rate / 1000);
}

static void feed(struct rig *r)
{
    int nudge;
    double heard = r->bt + r->latency + noise(r->noise_ms) * r->rate / 1000;
    long move = mirror_sync_step(&r->sync, (long)heard, (long)r->jack, r->period,
                                 (long)r->trim_ms * r->rate / 1000, r->rate, &nudge);

    r->jack += r->period + move + (move == -r->period ? 0 : nudge);
    r->moved += labs(move);
    r->nudged += labs(nudge);
}

static void run(struct rig *r, double seconds)
{
    double end = r->t + seconds;

    while (r->t < end)
    {
        double dt = (r->period / 2.0) / r->rate + fabs(noise(0.010));
        r->t += dt;
        r->bt -= dt * r->rate * (1 + r->bt_ppm / 1e6);
        r->jack -= dt * r->rate * (1 + r->jack_ppm / 1e6);
        if (r->jack < r->lowest)
            r->lowest = r->jack;
        while (r->bt <= 3 * r->period)
        {
            r->bt += r->period;
            feed(r);
        }
    }
}

/* The furthest apart over a stretch, once it has had time to settle */
static double worst(struct rig *r, double seconds)
{
    double w = 0, end = r->t + seconds;

    while (r->t < end)
    {
        run(r, 0.05);
        if (fabs(off_ms(r)) > w)
            w = fabs(off_ms(r));
    }
    return w;
}

static void test_start(void)
{
    static const int wrong_ms[] = { -140, -46, -20, 0, 20, 46, 140, 400 };

    TEST("in step soon after any start");
    for (unsigned i = 0; i < sizeof(wrong_ms) / sizeof(wrong_ms[0]); i++)
    {
        struct rig r;
        rig_init(&r, 44100, 2048, 200);
        run(&r, 0.1);
        r.jack += wrong_ms[i] * 44.1;
        run(&r, 6);
        double w = worst(&r, 20);
        CHECK(w < 5, "%d ms out at the start: still %.1f ms", wrong_ms[i], w);
    }
}

static void test_rates(void)
{
    static const struct { long rate, period; } fmt[] = {
        { 44100, 1024 }, { 48000, 2048 }, { 96000, 4096 }, { 192000, 16384 },
    };

    TEST("in step at every rate");
    for (unsigned i = 0; i < sizeof(fmt) / sizeof(fmt[0]); i++)
    {
        struct rig r;
        rig_init(&r, fmt[i].rate, fmt[i].period, 100);
        run(&r, 8);
        double w = worst(&r, 20);
        CHECK(w < 5, "%ld Hz: %.1f ms", fmt[i].rate, w);
    }
}

static void test_drift(void)
{
    TEST("two clocks that disagree stay in step");
    for (int ppm = -150; ppm <= 150; ppm += 100)
    {
        struct rig r;
        rig_init(&r, 44100, 2048, 200);
        r.jack_ppm = ppm;
        run(&r, 6);
        r.moved = 0;
        double w = worst(&r, 600);
        CHECK(w < 5, "%d ppm: %.1f ms over ten minutes", ppm, w);
        CHECK(r.moved == 0, "%d ppm: %ld frames in one go, a gap", ppm, r.moved);
    }
}

static void test_quiet(void)
{
    struct rig r;

    TEST("noise alone is left alone");
    rig_init(&r, 44100, 2048, 200);
    run(&r, 10);
    r.moved = r.nudged = 0;
    run(&r, 600);
    CHECK(r.moved == 0, "%ld frames", r.moved);
    CHECK(r.nudged < 600, "%ld single frames in ten minutes", r.nudged);
}

static void test_trim(void)
{
    static const int step_ms[] = { 5, -5, 10, -10, 100, -100 };

    TEST("a new trim is heard at once, and is the trim");
    for (unsigned i = 0; i < sizeof(step_ms) / sizeof(step_ms[0]); i++)
    {
        struct rig r;
        rig_init(&r, 44100, 2048, 300);
        run(&r, 10);
        double before = r.jack - r.bt;
        r.trim_ms += step_ms[i];
        /* leaving frames out takes as many periods as there are to leave */
        run(&r, 0.06 + (step_ms[i] < 0 ? -step_ms[i] : 0) / 1000.0);
        double moved = (r.jack - r.bt - before) / 44.1;
        CHECK(fabs(moved - step_ms[i]) < 1, "%d ms asked, %.2f ms moved",
              step_ms[i], moved);
        CHECK(worst(&r, 30) < 5, "%d ms: did not hold", step_ms[i]);
    }
}

static void test_headset_moves(void)
{
    struct rig r;

    TEST("the headset's own delay changes");
    for (int ms = -90; ms <= 90; ms += 30)
    {
        rig_init(&r, 44100, 2048, 200);
        run(&r, 10);
        r.latency += ms * 44.1;
        run(&r, 10);
        double w = worst(&r, 20);
        CHECK(w < 5, "%d ms: still %.1f ms out", ms, w);
    }
}

static void test_never_dry(void)
{
    struct rig r;

    TEST("the jack never runs dry");
    rig_init(&r, 44100, 2048, -500);
    run(&r, 0.1);       /* the first period is in */
    r.lowest = r.jack;
    run(&r, 6);
    r.moved = 0;
    run(&r, 60);
    CHECK(r.lowest > 0, "%.0f frames left", r.lowest);
    CHECK(r.moved == 0, "%ld frames in one go, a gap", r.moved);
    /* down there every trim is the same: moving between them does nothing */
    r.moved = 0;
    r.trim_ms = -450;
    run(&r, 1);
    CHECK(r.moved == 0, "%ld frames", r.moved);
}

int main(void)
{
    test_start();
    test_rates();
    test_drift();
    test_quiet();
    test_trim();
    test_headset_moves();
    test_never_dry();
    printf("%d checks, %d failed\n", tests_run, tests_failed);
    return tests_failed != 0;
}
