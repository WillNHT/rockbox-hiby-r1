#ifndef __HIBY_REPORT_H__
#define __HIBY_REPORT_H__

#include <stdbool.h>
#include <stddef.h>

/* What the logs say, with what only the user knows, onto the card */
bool hiby_report_save(const char *note);

/* Has the user let this player open issues in their name? */
bool hiby_report_signed_in(void);

/* These wait for GitHub: not from a Rockbox thread. */

/* Starts a sign-in: the code to type at github.com/login/device */
bool hiby_report_ask_code(char *code, size_t len);
/* Every 5 seconds from then on: 1 once the code was typed and the player
 * signed in, 0 before that, -1 if it was refused or took too long */
int hiby_report_ask_key(void);
/* Sends every report waiting: 1 if all went, -1 if GitHub turned one down,
 * which it may not do a little later, 0 if it could not be asked */
int hiby_report_send(void);

#endif /* __HIBY_REPORT_H__ */
