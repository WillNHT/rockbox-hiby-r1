/* sim_ctrl.c prints a backtrace on a signal; the web has neither. */
static inline int backtrace(void **buf, int n) { (void)buf; (void)n; return 0; }
static inline void backtrace_symbols_fd(void **buf, int n, int fd)
{ (void)buf; (void)n; (void)fd; }
