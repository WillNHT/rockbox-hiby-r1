/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 * $Id$
 *
 *
 * Copyright (c) 2018 Marcin Bukat
 * Copyright (c) 2025 Solomon Peachy
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 *
 ****************************************************************************/

//#define LOGF_ENABLE

#include "config.h"
#include "audio.h"
#include "audiohw.h"
#include "button.h"
#include "system.h"
#include "kernel.h"
#include "panic.h"
#include "sysfs.h"
#include "alsa-controls.h"
#include "pcm-alsa-hiby.h"
#include "sound.h"
#include "settings.h"
#include "fixedpoint.h"

#include "logf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int hiby_has_valid_output(void);

static int hw_init = 0;

static long int vol_l_hw = 255;
static long int vol_r_hw = 255;
static long int last_ps = -1;

static int muted = -1;

/* pcm-alsa.c */
void hiby_pcm_set_bt_gain(int left, int right);

/* The headset's gain (16.16) for a volume: the top of the player's range is
 * all the headset has, the bottom is off, and in between it moves by the
 * same dB as the jack */
static int hiby_bt_gain(int volume_cb)
{
    if (volume_cb <= sound_min(SOUND_VOLUME))
        return 0;
    return fp_factor(fp_div(volume_cb - sound_max(SOUND_VOLUME), 10, 16), 16);
}

/* The headset itself all the way up, for the gain above to work under:
 * bluealsa's mixer control is the headset's own volume (AVRCP), where it
 * takes one. Once per connection, so its buttons can turn it down after. */
void hiby_bt_mixer_full(void)
{
    snd_mixer_t *mixer;
    snd_mixer_elem_t *elem;

    if (snd_mixer_open(&mixer, 0) < 0)
        return;
    if (snd_mixer_attach(mixer, "bluealsa") == 0
        && snd_mixer_selem_register(mixer, NULL, NULL) == 0
        && snd_mixer_load(mixer) == 0)
    {
        for (elem = snd_mixer_first_elem(mixer); elem; elem = snd_mixer_elem_next(elem))
        {
            long min, max;
            if (!snd_mixer_selem_has_playback_volume(elem))
                continue;
            snd_mixer_selem_get_playback_volume_range(elem, &min, &max);
            snd_mixer_selem_set_playback_volume_all(elem, max);
        }
    }
    snd_mixer_close(mixer);
}

void audiohw_mute(int mute)
{
    if (hw_init < 0 || muted == mute)
        return;

    muted = mute;

    alsa_controls_set_bool("Mute Output", !!mute);
}

int hiby_get_outputs(void){
    long int ps = hiby_has_valid_output();

    hiby_set_output(ps);

    return ps;
}

void hiby_set_output(int ps)
{
    if (!hw_init || muted) return;

    // Default to headset if nothing was ever inserted; otherwise, R3 Pro II crashes on playback
    if (ps == 0)
    {
        ps = last_ps > 0 ? last_ps : 2;
    }

    if (last_ps != ps)
    {
        logf("set out %d/%d", ps, last_ps);
        /* Output port switch */
        last_ps = ps;
        alsa_controls_set_ints("Output Port Switch", 1, &last_ps);
        audiohw_set_volume(vol_l_hw, vol_r_hw);
        // Enable/disable inline controls(OF also uses ps = 5 for inline controls)
        // if (ps == 2)
        // {
        // sysfs_set_string("/sys/devices/platform/earpods_adc/earpods_adc/earpods_adc_sw", "on"); 
        // } else if (last_ps == 2)
        // {
        //     sysfs_set_string("/sys/devices/platform/earpods_adc/earpods_adc/earpods_adc_sw", "off"); 
        // }
    }
}

void audiohw_preinit(void)
{
    logf("hw preinit");
    alsa_controls_init("default");
    hw_init = 1;

    audiohw_mute(false);  /* No need ? */
    alsa_controls_set_bool("DOP_EN", 0); //isDSD
}

void audiohw_postinit(void)
{
    logf("hw postinit");
}

void audiohw_close(void)
{
    logf("hw close");
    hw_init = 0;
    alsa_controls_close();
}

void audiohw_set_frequency(int fsel)
{
    (void)fsel;
}

void audiohw_set_volume(int vol_l, int vol_r)
{
    logf("hw vol %d %d", vol_l, vol_r);

    long l,r;

    vol_l_hw = vol_l;
    vol_r_hw = vol_r;

    l = -vol_l/5;
    r = -vol_r/5;

    hiby_pcm_set_bt_gain(hiby_bt_gain(vol_l), hiby_bt_gain(vol_r));

    if (!hw_init)
        return;

    alsa_controls_set_ints("Left Playback Volume", 1, &l);
    alsa_controls_set_ints("Right Playback Volume", 1, &r);
}

void audiohw_set_filter_roll_off(int value)
{
    logf("rolloff %d", value);
    /* 0 = Sharp;
     *       1 = Slow;
     *       2 = Short Sharp
     *       3 = Short Slow
     *       4 = Super Slow */
    long int value_hw = value;
    alsa_controls_set_ints("Digital Filter", 1, &value_hw);

}
