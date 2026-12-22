// The log, and the checks the app makes of itself: on the console they go to xsdk's log, default.log beside the .xex,
// and in the tests GitHub runs on its own machines to the terminal.

#ifndef APP_LOG_H
#define APP_LOG_H

#include <stdbool.h>

#ifdef __XSDK__
#include "xsdk/log.h"
#define app_log xsdk_log_write
#else
#include <stdio.h>
#define app_log(...) (printf(__VA_ARGS__), putchar('\n'))
#endif

// Logs "PASS: name" or "FAIL: name" and counts it.
void app_check(const char *name, bool passed);
// Logs "checks: <n> passed, <m> failed".
void app_log_checks(void);

#endif
