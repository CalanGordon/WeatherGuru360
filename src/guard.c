#include "guard.h"

#include <stdio.h>
#include <string.h>

enum {
	CARRY_MAGIC = 0x57474331, // "WGC1"
	BEAT_MAGIC = 0x57474231, // "WGB1"
};

// Titles load at 0x82000000 (xsdk:src/xsdk.ld); the kernel and XAM are below it.
static const uint32_t IMAGE_FIRST = 0x82000000u;
static const uint32_t IMAGE_END = 0x8C000000u;

static const char *const stage_names[GUARD_STAGES] = {
	[GUARD_STARTING] = "starting up",
	[GUARD_INPUT] = "reading the pad",
	[GUARD_STEER] = "moving the view",
	[GUARD_CLOUDS] = "taking the clouds' map",
	[GUARD_CAR] = "placing the car and the street",
	[GUARD_PREPARE] = "choosing what to draw",
	[GUARD_PRESENT] = "waiting for the display",
	[GUARD_DRAW_CLOUDS] = "drawing the clouds",
	[GUARD_DRAW] = "drawing the ground",
	[GUARD_TEXT] = "writing the text",
	[GUARD_CHECK] = "checking a frame",
	[GUARD_PRESENT_END] = "handing the frame over",
	[GUARD_LEAVING] = "ending",
	[GUARD_ENDED] = "ended",
};

const char *guard_stage_name(GuardStage stage)
{
	return (uint32_t)stage < GUARD_STAGES ? stage_names[stage] : "somewhere unknown";
}

GuardVerdict guard_judge(GuardStage stage, double stood_seconds, bool guide_open, bool said)
{
	if (stage == GUARD_ENDED || (uint32_t)stage >= GUARD_STAGES)
		return GUARD_WAIT;
	double say = GUARD_SAY_SECONDS;
	double act = GUARD_RESTART_SECONDS;
	GuardVerdict then = GUARD_RESTART;
	if (stage == GUARD_STARTING) {
		say = GUARD_START_SAY_SECONDS;
		then = GUARD_WAIT;
	} else if (stage == GUARD_LEAVING) {
		say = GUARD_LEAVE_SAY_SECONDS;
		act = GUARD_LEAVE_END_SECONDS;
		then = GUARD_END;
	}
	if (then != GUARD_WAIT && stood_seconds >= act && !guide_open)
		return then;
	if (stood_seconds >= say && !said)
		return GUARD_SAY;
	return GUARD_WAIT;
}

bool guard_fault_fatal(uint32_t code, uint32_t at)
{
	// An error (the code's top two bits), or a store or load the CPU can't make where it was asked to.
	const bool error = code >> 30 == 3 || code == 0x80000002u;
	return error && at >= IMAGE_FIRST && at < IMAGE_END;
}

const char *guard_fault_name(uint32_t code)
{
	switch (code) {
	case 0xC0000005u:
		return "memory that isn't there";
	case 0x80000002u:
		return "a number at an address it can't be at";
	case 0xC000001Du:
		return "no instruction";
	case 0xC0000096u:
		return "an instruction a title may not run";
	case 0xC00000FDu:
		return "the stack ran out";
	default:
		return "a fault";
	}
}

uint32_t guard_restarts_next(uint32_t before, double ran_seconds)
{
	return ran_seconds >= GUARD_SETTLED_SECONDS ? 1 : before + 1;
}

uint32_t guard_place_trust(uint32_t restarts)
{
	return restarts <= 1 ? 2 : restarts == 2 ? 1 : 0;
}

static bool within(double value, double least, double most)
{
	// False for a value that is no number, too.
	return value >= least && value <= most;
}

bool guard_place_sound(const GuardPlace *place)
{
	const double quarter = 1.5707963267948966;
	return within(place->lat, -quarter, quarter) && within(place->lon, -1000.0, 1000.0) &&
		within(place->altitude, 0.0, 100.0) && within(place->tilt, -4.0, 4.0) &&
		within(place->heading, -1000.0, 1000.0) && within(place->clock_offset, -1e7, 1e7) &&
		within(place->car_lat, -quarter, quarter) && within(place->car_lon, -1000.0, 1000.0) &&
		within(place->car_heading, -1000.0, 1000.0) && place->field >= -1 && place->field < 64;
}

// FNV-1a over the bytes of a record before its sum.
static uint32_t sum_of(const void *record, size_t bytes)
{
	const uint8_t *const at = record;
	uint32_t sum = 2166136261u;
	for (size_t i = 0; i < bytes; i++)
		sum = (sum ^ at[i]) * 16777619u;
	return sum;
}

void guard_carry_seal(GuardCarry *carry)
{
	carry->magic = CARRY_MAGIC;
	carry->bytes = sizeof *carry;
	carry->reason[GUARD_REASON_MAX - 1] = 0;
	if (carry->caller_count > GUARD_CALLERS_MAX)
		carry->caller_count = GUARD_CALLERS_MAX;
	carry->sum = sum_of(carry, offsetof(GuardCarry, sum));
}

bool guard_carry_read(GuardCarry *carry, const void *bytes, size_t size_bytes)
{
	if (size_bytes < sizeof *carry)
		return false;
	memcpy(carry, bytes, sizeof *carry);
	if (carry->magic != CARRY_MAGIC || carry->bytes != sizeof *carry ||
		carry->sum != sum_of(carry, offsetof(GuardCarry, sum)))
		return false;
	if (carry->caller_count > GUARD_CALLERS_MAX || carry->restarts == 0 || !guard_place_sound(&carry->place))
		return false;
	carry->reason[GUARD_REASON_MAX - 1] = 0;
	return true;
}

void guard_beat_seal(GuardBeat *beat)
{
	beat->magic = BEAT_MAGIC;
	beat->bytes = sizeof *beat;
	beat->sum = sum_of(beat, offsetof(GuardBeat, sum));
}

bool guard_beat_read(GuardBeat *beat, const void *bytes, size_t size_bytes)
{
	if (size_bytes < sizeof *beat)
		return false;
	memcpy(beat, bytes, sizeof *beat);
	return beat->magic == BEAT_MAGIC && beat->bytes == sizeof *beat && beat->sum == sum_of(beat, offsetof(GuardBeat, sum));
}

static size_t length_of(int written, size_t line_bytes)
{
	if (written < 0 || line_bytes == 0)
		return 0;
	return (size_t)written < line_bytes ? (size_t)written : line_bytes - 1;
}

size_t guard_beat_describe(char *line, size_t line_bytes, const GuardBeat *beat)
{
	// A frame that stood when the record was last written is a freeze; frames that still came and then
	// nothing is the console itself stopping, the power going, or the app left through the Guide.
	const char *const how = beat->stood_tenths >= (uint32_t)(GUARD_SAY_SECONDS * 10.0) ? "with a frame standing"
		: beat->guide_open ? "with the Guide open, so most likely left through it"
		: "with frames still coming, so the whole console stopped, or the app was left by the Guide or the power";
	const int written = snprintf(line, line_bytes,
		"the run before this one never ended: its last record is of %u s in, %s; the drawing thread was %s, %u.%u s "
		"into frame %u, %u MB free and %u at the least, %u km up%s%s%s",
		(unsigned)beat->seconds, how, guard_stage_name((GuardStage)beat->stage), (unsigned)(beat->stood_tenths / 10),
		(unsigned)(beat->stood_tenths % 10), (unsigned)beat->frames, (unsigned)beat->free_mb, (unsigned)beat->lowest_mb,
		(unsigned)beat->height_km, beat->showing & GUARD_SHOWING_EARTH ? ", on Google's tiles" : "",
		beat->showing & GUARD_SHOWING_STREET ? ", on the street's photographs" : "",
		beat->showing & GUARD_SHOWING_CAR ? ", with a car" : "");
	return length_of(written, line_bytes);
}

size_t guard_carry_describe(char *line, size_t line_bytes, const GuardCarry *carry)
{
	const int written = snprintf(line, line_bytes,
		"the guard started this run, the %u%s in a row, after one of %u s stopped: %s; the drawing thread was %s, %u MB "
		"free and %u at the least", (unsigned)carry->restarts,
		carry->restarts == 1 ? "st" : carry->restarts == 2 ? "nd" : carry->restarts == 3 ? "rd" : "th",
		(unsigned)carry->ran_seconds, carry->reason, guard_stage_name((GuardStage)carry->stage),
		(unsigned)carry->free_mb, (unsigned)carry->lowest_mb);
	return length_of(written, line_bytes);
}

size_t guard_carry_callers(char *line, size_t line_bytes, const GuardCarry *carry)
{
	size_t used = 0;
	if (line_bytes)
		line[0] = 0;
	for (uint32_t i = 0; i < carry->caller_count && i < GUARD_CALLERS_MAX && used + 1 < line_bytes; i++) {
		const int written = snprintf(line + used, line_bytes - used, "%s%08X", i == 0 ? "called from " : " ",
			(unsigned)carry->callers[i]);
		used += length_of(written, line_bytes - used);
	}
	return used;
}
