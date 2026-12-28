/* There is no /dev/rtc0 to set, but rtc.c wants the words for it. */
#include <time.h>
struct rtc_time { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year,
                      tm_wday, tm_yday, tm_isdst; };
#define RTC_SET_TIME 0
