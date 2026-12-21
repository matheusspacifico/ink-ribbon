/* Log file on the SD card, for copying off the console (FTPD) and reading on
 * the PC. One file per run:
 *
 *   sdmc:/3ds/ink-ribbon/log.txt        this run
 *   sdmc:/3ds/ink-ribbon/log.prev.txt   the run before (kept in case the
 *                                       console was restarted after a crash)
 *
 * Every line is flushed as it is written so that the tail survives a crash.
 * That makes a call cost an SD write: do not log from per-frame paths.
 */
#ifndef INK_RIBBON_LOG_H
#define INK_RIBBON_LOG_H

#include <stdbool.h>

/* Opens the log and writes a header (build id, console model, memory).
 * `mirror_to_stdout` also prints every line to the libctru console.
 * Safe to call when the SD card is unavailable: logging becomes a no-op. */
void log_open(const char *app_name, bool mirror_to_stdout);

/* printf-style; a newline is appended. Prefixed with milliseconds since
 * log_open. */
void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

void log_close(void);

#endif
