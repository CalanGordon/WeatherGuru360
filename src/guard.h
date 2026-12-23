// The guard against the app stopping without a word, with no xsdk call in it: what a frame that stands still
// calls for, which faults are the app's own, what a run that the guard starts again takes with it, and the
// record a run keeps of itself on disk, so the next run can say how the one before it ended. A new run
// overwrites the log (xsdk opens it afresh), so what a stopped run knew travels in these or not at all.
// src/guard_watch.c is the part that runs on the console.

#ifndef APP_GUARD_H
#define APP_GUARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Where the drawing thread is, which it says as it goes: the watch names it when a frame stands.
typedef enum {
	GUARD_STARTING,
	GUARD_INPUT,
	GUARD_STEER,
	GUARD_CLOUDS,
	GUARD_CAR,
	GUARD_PREPARE,
	GUARD_PRESENT,
	GUARD_DRAW_CLOUDS,
	GUARD_DRAW,
	GUARD_TEXT,
	GUARD_CHECK,
	GUARD_PRESENT_END,
	GUARD_LEAVING,
	GUARD_ENDED,
	GUARD_STAGES
} GuardStage;

// What the watch does about a frame that stands: nothing yet, a line in the log, the app started again, or
// the app ended, back to Aurora.
typedef enum { GUARD_WAIT, GUARD_SAY, GUARD_RESTART, GUARD_END } GuardVerdict;

enum {
	GUARD_REASON_MAX = 200,
	GUARD_CALLERS_MAX = 12,
	// A run started again this many times in a row, each within GUARD_SETTLED_SECONDS, isn't started again.
	GUARD_RESTARTS_MAX = 3,
	// What XAM carries from a title to the one it launches (xsdk:docs/GUIDE.md, "Launching").
	GUARD_CARRY_MAX = 1020,
	GUARD_LINE_MAX = 480,
};

// A frame is said to stand after this long, and the app is started again after this long. Starting up is
// only ever said, as nothing there is drawn yet; leaving is ended, not started again.
#define GUARD_SAY_SECONDS 3.0
#define GUARD_RESTART_SECONDS 10.0
#define GUARD_START_SAY_SECONDS 30.0
#define GUARD_LEAVE_SAY_SECONDS 15.0
#define GUARD_LEAVE_END_SECONDS 45.0
// A run this long had got over whatever stopped the one before it.
#define GUARD_SETTLED_SECONDS 120.0

// Where the view was and what was on, for the run that follows: the latitude a map's, not the sphere's
// under Google's tiles (earth.h).
typedef struct {
	double lat;
	double lon;
	double clock_offset;
	double car_lat;
	double car_lon;
	float altitude;
	float tilt;
	float heading;
	float car_heading;
	int32_t field;
	uint8_t hud;
	uint8_t atlas_on;
	uint8_t clouds_on;
	uint8_t street_on;
	uint8_t car;
	uint8_t spare[3];
} GuardPlace;

// What a run the guard starts again takes with it, as launch data.
typedef struct {
	uint32_t magic;
	uint32_t bytes;
	// How many runs in a row the guard has started, this one with them.
	uint32_t restarts;
	// Of the run that stopped: how long it had run, its free memory then and at its least, megabytes, where
	// its drawing thread was, and the return addresses on the stack of the thread that faulted, if one did.
	uint32_t ran_seconds;
	uint32_t free_mb;
	uint32_t lowest_mb;
	uint32_t stage;
	uint32_t caller_count;
	uint32_t callers[GUARD_CALLERS_MAX];
	GuardPlace place;
	char reason[GUARD_REASON_MAX];
	uint32_t sum;
} GuardCarry;
_Static_assert(sizeof(GuardCarry) <= GUARD_CARRY_MAX, "a carry is launch data");

// What a run keeps of itself on disk, written again every few seconds.
typedef struct {
	uint32_t magic;
	uint32_t bytes;
	// 1 once the run ended by itself: Back, or the guard starting it again.
	uint32_t ended;
	uint32_t seconds;
	uint32_t frames;
	uint32_t stage;
	// How long the frame had stood when this was written, tenths of a second.
	uint32_t stood_tenths;
	uint32_t guide_open;
	uint32_t free_mb;
	uint32_t lowest_mb;
	// The camera's height, km, and what was on screen: 1 Google's tiles, 2 the street's photographs, 4 a car.
	uint32_t height_km;
	uint32_t showing;
	uint32_t sum;
} GuardBeat;

enum { GUARD_SHOWING_EARTH = 1, GUARD_SHOWING_STREET = 2, GUARD_SHOWING_CAR = 4 };

const char *guard_stage_name(GuardStage stage);
// What a frame that has stood for so long at a stage calls for. With the Guide open nothing is ended or
// started again: a title that ends under the Guide hangs the console. `said` is whether it has been logged.
GuardVerdict guard_judge(GuardStage stage, double stood_seconds, bool guide_open, bool said);

// Whether a fault is the app's own and so the end of the run: an error's code, at an instruction in the
// title's image. One in the kernel's or XAM's code may be one they catch themselves, and is passed on.
bool guard_fault_fatal(uint32_t code, uint32_t at);
const char *guard_fault_name(uint32_t code);

// How many restarts in a row the next run would be, after `before` and a run of so many seconds.
uint32_t guard_restarts_next(uint32_t before, double ran_seconds);
// How much of the place a run restores after so many restarts in a row: 2 all of it, 1 the place looked at
// from high up with no car, 0 none, as the place may be what stops the app.
uint32_t guard_place_trust(uint32_t restarts);
bool guard_place_sound(const GuardPlace *place);

void guard_carry_seal(GuardCarry *carry);
// False unless the bytes are a carry as guard_carry_seal left it, with a place that can be.
bool guard_carry_read(GuardCarry *carry, const void *bytes, size_t size_bytes);
void guard_beat_seal(GuardBeat *beat);
bool guard_beat_read(GuardBeat *beat, const void *bytes, size_t size_bytes);
// A line for the log about a run whose record says it never ended; returns its length.
size_t guard_beat_describe(char *line, size_t line_bytes, const GuardBeat *beat);
// The same about a run the guard started again; and, on a line of its own, as a log's line is 512 bytes,
// the return addresses of the thread that faulted, or nothing where none did.
size_t guard_carry_describe(char *line, size_t line_bytes, const GuardCarry *carry);
size_t guard_carry_callers(char *line, size_t line_bytes, const GuardCarry *carry);

#endif
