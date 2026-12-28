/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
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
#ifndef __DEBUGLOG_LINUX_H__
#define __DEBUGLOG_LINUX_H__

#include <stdbool.h>
#include <stddef.h>

/* root is where the card is, a real filesystem path. Works out how the last
 * session ended; call it once, before anything logs. */
void debuglog_init(const char *root);
/* The session ends the way it should: anything else is noticed next time */
void debuglog_end(const char *how);
/* How the last session ended */
const char *debuglog_last_session(void);

/* A line on the card, and in the trail */
void hiby_debug_log(const char *format, ...);
/* In the trail only: too many of them for the card */
void debuglog_crumb(const char *format, ...);
void debuglog_action(int context, int action);
/* The last few KB of both, oldest first */
size_t debuglog_trail(char *buf, size_t len);

/* Nothing is written to the card while a PC has it */
void debuglog_hold(bool hold);
bool debuglog_held(void);

/* Async-signal-safe: the trail into fd, and the session marked as crashed */
void debuglog_crashed(int fd);

#endif
