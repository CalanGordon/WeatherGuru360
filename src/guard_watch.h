// The guard on the console (src/guard.h has what it decides by): a handler for the app's own faults and a
// thread that watches the frames, each of which logs what it found and starts the app again where it was,
// in place of a picture that stands still; and a record of the run on disk, guard.dat beside the .xex, with
// a line in guard.log for every run that didn't end by itself, as a new run overwrites the log.

#ifndef APP_GUARD_WATCH_H
#define APP_GUARD_WATCH_H

#include <stdbool.h>
#include <stdint.h>

#include "guard.h"

typedef struct {
	// Whether the kernel took the fault handler, how often a frame was said to stand, the faults passed on as
	// not the app's own, the records written, and free memory now and at its least, megabytes.
	bool handler_set;
	uint32_t said;
	uint32_t passed_on;
	uint32_t beats;
	uint32_t free_mb;
	uint32_t lowest_mb;
} GuardCounts;

// From main, on the drawing thread, before anything is drawn: reads what the run before left, sets the fault
// handler and starts the watch.
void guard_start(void);
// Whether the guard started this run, and with what.
bool guard_resumed(GuardCarry *carry);
// The drawing thread says where it is; with GUARD_INPUT a frame begins.
void guard_mark(GuardStage stage);
// Once a frame: whether the Guide is open, where the view is, the camera's height and what is on screen
// (GUARD_SHOWING_*).
void guard_frame(bool guide_open, const GuardPlace *place, uint32_t height_km, uint32_t showing);
// Starts the app again for a reason of the app's own, as when the GPU stops answering. Returns only if the
// Guide is open, under which a title mustn't end.
void guard_restart(const char *reason);
// A clean end: the watch stops and the record says so.
void guard_stop(void);
void guard_counts(GuardCounts *counts);
// The megabytes of memory the title has free, or 0 if the kernel won't say.
uint32_t guard_free_mb(void);
// For trying the guard on the console: a store to no address, and a frame that never ends.
void guard_try_fault(void);
void guard_try_stall(void);

#endif
