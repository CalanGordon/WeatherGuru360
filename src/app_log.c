#include "app_log.h"

#include <pthread.h>
#include <stdint.h>

// Checks are logged from the drawing thread and the network's. The lock is never destroyed.
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t passed_count;
static uint32_t failed_count;

void app_check(const char *name, bool passed)
{
	app_log("%s: %s", passed ? "PASS" : "FAIL", name);
	pthread_mutex_lock(&lock);
	passed_count += passed;
	failed_count += !passed;
	pthread_mutex_unlock(&lock);
}

void app_log_checks(void)
{
	pthread_mutex_lock(&lock);
	const uint32_t passed = passed_count;
	const uint32_t failed = failed_count;
	pthread_mutex_unlock(&lock);
	app_log("checks: %u passed, %u failed", (unsigned)passed, (unsigned)failed);
}
