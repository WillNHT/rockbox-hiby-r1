#ifndef __HIBY_REPORT_H__
#define __HIBY_REPORT_H__

#include <stdbool.h>

/* What the logs say, with what only the user knows, onto the card */
bool hiby_report_save(const char *note);
/* Is there a report.conf to say where reports go? */
bool hiby_report_has_address(void);
/* Sends every report waiting; false if one would not go. Blocks: not from a
 * Rockbox thread. */
bool hiby_report_send(void);

#endif /* __HIBY_REPORT_H__ */
