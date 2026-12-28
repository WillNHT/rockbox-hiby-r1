/***************************************************************************
 * Dual output: keeping the jack in step with the Bluetooth headset.
 *
 * No Rockbox in here, so tools/bt_test can run it against two made up
 * clocks. All lengths are in frames.
 ****************************************************************************/

#ifndef PCM_MIRROR_SYNC_H
#define PCM_MIRROR_SYNC_H

#include <stdbool.h>

/* A single reading further out than this is a real move (start, seek), not
 * noise: 150 ms */
#define MIRROR_JUMP(rate)    ((rate) * 3 / 20)
/* After a start the error is averaged over this many periods and put right
 * in one go, until it is small enough to nudge */
#define MIRROR_SETTLE        32
#define MIRROR_SETTLED(rate) ((rate) / 200)     /* 5 ms */
/* From then on it is averaged over about this many, and nudged once it is
 * past NUDGE until it is under DONE */
#define MIRROR_AVERAGE       128
#define MIRROR_NUDGE(rate)   ((rate) / 400)     /* 2.5 ms */
#define MIRROR_DONE(rate)    ((rate) / 2000)    /* 0.5 ms */
/* Averaged, and this far out: the headset's own delay moved. Start again. */
#define MIRROR_MOVED(rate)   ((rate) / 100)     /* 10 ms */
#define MIRROR_NUDGE_FRAMES  2                  /* a period */

struct mirror_sync
{
    long trim;      /* the user's offset, as last applied */
    long owed;      /* silence still to add (+), frames still to leave out (-) */
    long sum;       /* of the errors while settling, then average * AVERAGE */
    int seen;       /* periods since the last start */
    bool nudging;
};

/* How much the jack should hold once this period is in: as much as the
 * headset does, and the trim. It is fed a period at a time by a pump that
 * can be most of another late, so with less than three it runs dry. */
static inline long mirror_sync_want(long headset, long trim, long count)
{
    long want = headset + trim;
    return want < 3 * count ? 3 * count : want;
}

/* The jack has nothing queued - just opened, or it ran dry: fill it up */
static inline void mirror_sync_start(struct mirror_sync *s, long headset,
                                     long count, long trim)
{
    s->trim = trim;
    s->owed = mirror_sync_want(headset, trim, count) - count;
    s->sum = 0;
    s->seen = 0;
    s->nudging = false;
}

/* Before a period of count frames goes to the jack: headset and jack are
 * what each has queued, read together - the headset with this period in,
 * the jack without. Returns the frames of silence to add (+) or the frames
 * to leave out of the period (-), and in *nudge the single frames to repeat
 * (+) or skip (-) in it. */
static inline long mirror_sync_step(struct mirror_sync *s, long headset, long jack,
                                    long count, long trim, long rate, int *nudge)
{
    long want = mirror_sync_want(headset, trim, count);
    long err, now;

    *nudge = 0;
    /* a new trim moves the jack by just that, now: it is set by ear */
    if (trim != s->trim)
    {
        s->owed += want - mirror_sync_want(headset, s->trim, count);
        s->trim = trim;
    }

    err = want - jack - count - s->owed;
    if (err > MIRROR_JUMP(rate) || err < -MIRROR_JUMP(rate))
    {
        s->owed += err;
        s->sum = 0;
        s->seen = 0;
    }
    else if (s->seen < MIRROR_SETTLE)
    {
        s->sum += err;
        if (++s->seen == MIRROR_SETTLE)
        {
            err = s->sum / MIRROR_SETTLE;
            s->sum = err * MIRROR_AVERAGE;
            if (err > MIRROR_SETTLED(rate) || err < -MIRROR_SETTLED(rate))
            {
                /* and measured again, to see that it was all of it */
                s->owed += err;
                s->sum = 0;
                s->seen = 0;
            }
        }
    }
    else
    {
        s->sum += err - s->sum / MIRROR_AVERAGE;
        err = s->sum / MIRROR_AVERAGE;
        if (err > MIRROR_MOVED(rate) || err < -MIRROR_MOVED(rate))
        {
            s->owed += err;
            s->sum = 0;
            s->seen = 0;
            s->nudging = false;
        }
        else
        {
            long limit = s->nudging ? MIRROR_DONE(rate) : MIRROR_NUDGE(rate);
            s->nudging = err > limit || err < -limit;
            if (s->nudging)
            {
                *nudge = err > 0 ? MIRROR_NUDGE_FRAMES : -MIRROR_NUDGE_FRAMES;
                s->sum -= *nudge * MIRROR_AVERAGE;
            }
        }
    }

    now = s->owed < -count ? -count : s->owed;
    s->owed -= now;
    return now;
}

#endif /* PCM_MIRROR_SYNC_H */
