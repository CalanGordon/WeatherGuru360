#include "guard_watch.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_log.h"
#include "files.h"
#include "sound_out.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/thread.h"
#include "xsdk/xam.h"

// How the kernel hands a title its faults is xsdk's finding (xsdk:docs/HARDWARE.md, "How the kernel hands a
// title its faults, milestone 40's probe", and xsdk:tests/probe_fault.c): a handler set with xboxkrnl.exe's
// ordinal 0x36D is called on the faulting thread with a pointer to two words, the exception's record and the
// registers, all on that thread's stack; the record is laid out as Xenia's X_EXCEPTION_RECORD; and a title
// can be ended from inside the handler. A stack that runs out never reaches it: that still hangs the console.
enum {
	ORDINAL_SET_HANDLER = 0x36D,
	CONTINUE_SEARCH = 0,
	// Where the KPCR, which r13 holds, keeps the stack's highest address and its lowest.
	PCR_STACK_BASE = 0x70,
	PCR_STACK_END = 0x74,
	RECORD_BYTES = 0x50,
	RECORD_ADDRESS = 0x0C,
	RECORD_PARAMETERS = 0x10,
	CONTEXT_BYTES = 0x28,
	CONTEXT_IAR = 0x08,
	CONTEXT_LR = 0x0C,
	// r1's low word: the registers are 64 bits each from 0x18.
	CONTEXT_R1 = 0x24,
	TICK_MS = 200,
	// Faults that aren't the app's own are logged this many times, then only counted.
	PASSED_ON_LOGGED = 6,
	LOG_KEPT_BYTES = 48 * 1024,
	PATH_MAX_BYTES = 64,
};

static const double BEAT_SECONDS = 5.0;
static const char BEAT_PATH[] = "game:/guard.dat";
static const char LOG_PATH[] = "game:/guard.log";

typedef uint32_t (*SetHandler)(uint32_t first, uint32_t handler);

static struct {
	// Written by the drawing thread.
	volatile uint32_t marks;
	volatile uint32_t frames;
	volatile uint32_t stage;
	volatile uint32_t guide;
	volatile uint32_t height_km;
	volatile uint32_t showing;
	volatile uint32_t place_turn;
	GuardPlace place;
	// Written by the watch.
	volatile uint32_t lowest_mb;
	volatile uint32_t said;
	volatile uint32_t beats;
	volatile uint32_t stood_tenths;
	// Written by whoever gets there.
	volatile uint32_t passed_on;
	volatile uint32_t stop;
	volatile uint32_t restarting;
	// The stack's base of the thread that is in the fault handler, or 0.
	volatile uint32_t fault_owner;
	// A restart that waits for the Guide to close.
	volatile uint32_t waiting;
	char waiting_reason[GUARD_REASON_MAX];
	uint32_t waiting_callers[GUARD_CALLERS_MAX];
	uint32_t waiting_caller_count;
} state;

static double started;
static bool handler_set;
static bool watching;
static pthread_t watch_thread;
static uint32_t drawing_hardware_thread;
static uint32_t drawing_stack_base;
static char image_path[PATH_MAX_BYTES];
static GuardCarry resumed;
static bool was_resumed;

static double seconds_now(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

uint32_t guard_free_mb(void)
{
	MM_QUERY_STATISTICS_RESULT statistics = { .size = sizeof(statistics) };
	if (!NT_SUCCESS(MmQueryStatistics(&statistics)))
		return 0;
	return statistics.title.available_pages / (1024 * 1024 / 4096);
}

static void note_memory(void)
{
	const uint32_t free_mb = guard_free_mb();
	if (free_mb != 0 && (state.lowest_mb == 0 || free_mb < state.lowest_mb))
		state.lowest_mb = free_mb;
}

static void park(void) __attribute__((noreturn));

static void park(void)
{
	for (;;)
		(void)xsdk_thread_sleep(1000);
}

// The place as the drawing thread last gave it: read again if it was being written.
static void read_place(GuardPlace *place)
{
	for (uint32_t tries = 0; tries < 8; tries++) {
		const uint32_t turn = state.place_turn;
		*place = state.place;
		if (turn % 2 == 0 && turn == state.place_turn)
			return;
	}
}

static uint32_t read_word(uint32_t address)
{
	return *(volatile const uint32_t *)address;
}

static uint32_t stack_base(void)
{
	uint32_t pcr;
	__asm__("mr %0, 13" : "=r"(pcr));
	return read_word(pcr + PCR_STACK_BASE);
}

static bool on_stack(uint32_t address, uint32_t bytes)
{
	uint32_t pcr;
	__asm__("mr %0, 13" : "=r"(pcr));
	const uint32_t high = read_word(pcr + PCR_STACK_BASE);
	const uint32_t low = read_word(pcr + PCR_STACK_END);
	return address >= low && address < high && bytes <= high - address;
}

static void start_again(const char *reason, const uint32_t *callers, uint32_t caller_count)
	__attribute__((noreturn));

// Starts the app again, or ends it once it has stopped too often in a row; never returns. Nothing here asks
// for memory or a lock of the app's, as the thread that stopped may hold one, and the GPU and the display
// stay as they are, which XAM launches with as well as without (xsdk:docs/HARDWARE.md, "XAM's sockets and
// loader, milestone 56").
static void start_again(const char *reason, const uint32_t *callers, uint32_t caller_count)
{
	if (__atomic_exchange_n(&state.restarting, 1, __ATOMIC_ACQUIRE))
		park();
	static GuardCarry carry;
	memset(&carry, 0, sizeof carry);
	const double ran = seconds_now() - started;
	carry.restarts = guard_restarts_next(was_resumed ? resumed.restarts : 0, ran);
	carry.ran_seconds = (uint32_t)ran;
	carry.free_mb = guard_free_mb();
	carry.lowest_mb = state.lowest_mb;
	carry.stage = state.stage;
	carry.caller_count = caller_count < GUARD_CALLERS_MAX ? caller_count : GUARD_CALLERS_MAX;
	for (uint32_t i = 0; i < carry.caller_count; i++)
		carry.callers[i] = callers[i];
	read_place(&carry.place);
	(void)snprintf(carry.reason, sizeof carry.reason, "%s", reason);
	guard_carry_seal(&carry);
	if (carry.restarts > GUARD_RESTARTS_MAX) {
		xsdk_log_write("guard: the app has stopped %u times in a row, each soon after it started, so it ends here and "
			"isn't started again; this time, after %u s: %s", (unsigned)carry.restarts, (unsigned)carry.ran_seconds,
			reason);
		xsdk_log_close();
		// The audio driver calls the title back for every frame of sound: it is told to stop before the title goes.
		sound_out_cut();
		XamLoaderTerminateTitle();
		park();
	}
	const uint32_t taken = XamLoaderSetLaunchData(&carry, sizeof carry);
	xsdk_log_write("guard: starting the app again after %u s, where it was: %s%s", (unsigned)carry.ran_seconds, reason,
		taken == ERROR_SUCCESS ? "" : " (XAM wouldn't take what the next run was to be told)");
	xsdk_log_close();
	sound_out_cut();
	XamLoaderLaunchTitle(image_path, 0);
	park();
}

// Starts the app again unless the Guide is open, under which a title that ends hangs the console: then the
// watch does it once the Guide has closed, and this returns.
static void start_again_or_wait(const char *reason, const uint32_t *callers, uint32_t caller_count, bool guide_open)
{
	if (!guide_open || !watching)
		start_again(reason, callers, caller_count);
	if (__atomic_exchange_n(&state.waiting, 1, __ATOMIC_ACQUIRE))
		return;
	(void)snprintf(state.waiting_reason, sizeof state.waiting_reason, "%s", reason);
	state.waiting_caller_count = caller_count < GUARD_CALLERS_MAX ? caller_count : GUARD_CALLERS_MAX;
	for (uint32_t i = 0; i < state.waiting_caller_count; i++)
		state.waiting_callers[i] = callers[i];
	__atomic_store_n(&state.waiting, 2, __ATOMIC_RELEASE);
	xsdk_log_write("guard: the Guide is open, so the app is started again once it has closed");
}

// The record and the registers of a fault, from what the kernel passes its handler.
static bool find_fault(uint32_t first, uint32_t second, uint32_t *record, uint32_t *context)
{
	if (on_stack(first, 8)) {
		const uint32_t pointed_record = read_word(first);
		const uint32_t pointed_context = read_word(first + 4);
		if (on_stack(pointed_record, RECORD_BYTES) && on_stack(pointed_context, CONTEXT_BYTES)) {
			*record = pointed_record;
			*context = pointed_context;
			return true;
		}
	}
	if (on_stack(first, RECORD_BYTES) && on_stack(second, CONTEXT_BYTES)) {
		*record = first;
		*context = second;
		return true;
	}
	return false;
}

// The return addresses up the stack from a frame: a frame's first word is the frame above, which keeps its
// caller's address in its second word.
static uint32_t walk(uint32_t frame, uint32_t *callers, uint32_t count, uint32_t most)
{
	while (count < most && on_stack(frame, 8)) {
		const uint32_t above = read_word(frame);
		if (above <= frame || !on_stack(above, 8))
			break;
		callers[count++] = read_word(above + 4);
		frame = above;
	}
	return count;
}

static int32_t on_fault(uint32_t first, uint32_t second, uint32_t third, uint32_t fourth)
{
	(void)third;
	(void)fourth;
	const uint32_t mine = stack_base();
	// A fault inside the handler passes on rather than loops.
	if (state.fault_owner == mine)
		return CONTINUE_SEARCH;
	uint32_t record;
	uint32_t context;
	if (!find_fault(first, second, &record, &context)) {
		if (__atomic_fetch_add(&state.passed_on, 1, __ATOMIC_RELAXED) < PASSED_ON_LOGGED)
			xsdk_log_write("guard: a fault whose record isn't where the kernel was found to put it (%08X, %08X), "
				"passed on", (unsigned)first, (unsigned)second);
		return CONTINUE_SEARCH;
	}
	const uint32_t code = read_word(record);
	const uint32_t at = read_word(context + CONTEXT_IAR);
	const uint32_t lr = read_word(context + CONTEXT_LR);
	if (!guard_fault_fatal(code, at)) {
		// The kernel's and XAM's code may catch its own; if nothing does, the log has where it was.
		if (__atomic_fetch_add(&state.passed_on, 1, __ATOMIC_RELAXED) < PASSED_ON_LOGGED)
			xsdk_log_write("guard: a fault outside the app's own code, %08X at %08X called from %08X, passed on",
				(unsigned)code, (unsigned)at, (unsigned)lr);
		return CONTINUE_SEARCH;
	}
	// One thread at a time: a second one that faults meanwhile waits for the first's restart.
	uint32_t nobody = 0;
	if (!__atomic_compare_exchange_n(&state.fault_owner, &nobody, mine, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
		park();
	const uint32_t parameters = read_word(record + RECORD_PARAMETERS);
	const uint32_t wrote = parameters >= 2 ? read_word(record + RECORD_PARAMETERS + 4) : 0;
	const uint32_t touched = parameters >= 2 ? read_word(record + RECORD_PARAMETERS + 8)
		: parameters == 1 ? read_word(record + RECORD_PARAMETERS + 4) : 0;
	const bool drawing = mine == drawing_stack_base;
	static char reason[GUARD_REASON_MAX];
	(void)snprintf(reason, sizeof reason, "a fault on %s (hardware thread %u), %08X, %s: %s %08X at %08X",
		drawing ? "the drawing thread" : "a thread of the app's", (unsigned)xsdk_thread_hardware_thread(),
		(unsigned)code, guard_fault_name(code),
		parameters == 0 ? "no address given," : parameters == 1 ? "at address" : wrote ? "a store to" : "a load from",
		(unsigned)touched, (unsigned)at);
	static uint32_t callers[GUARD_CALLERS_MAX];
	callers[0] = lr;
	const uint32_t count = walk(read_word(context + CONTEXT_R1), callers, 1, GUARD_CALLERS_MAX);
	xsdk_log_write("guard: %s; the drawing thread was %s, %u MB free", reason,
		guard_stage_name((GuardStage)state.stage), (unsigned)guard_free_mb());
	static char line[GUARD_CALLERS_MAX * 9 + 1];
	size_t used = 0;
	for (uint32_t i = 0; i < count; i++)
		used += (size_t)snprintf(line + used, sizeof line - used, " %08X", (unsigned)callers[i]);
	xsdk_log_write("guard: called from%s", line);
	// On the drawing thread itself the Guide can be asked about here; another thread goes by its last word.
	const bool guide_open = drawing ? xsdk_system_ui_open() : state.guide != 0;
	start_again_or_wait(reason, callers, count, guide_open);
	// Only with the Guide open: this thread goes no further, as what it was doing can't go on.
	park();
	return CONTINUE_SEARCH;
}

static bool set_handler(void)
{
	HANDLE kernel = 0;
	const uint32_t error = XexGetModuleHandle("xboxkrnl.exe", &kernel);
	if (error != 0) {
		app_log("guard: XexGetModuleHandle(xboxkrnl.exe) failed: 0x%08X", (unsigned)error);
		return false;
	}
	void *slot = NULL;
	const NTSTATUS status = XexGetProcedureAddress(kernel, ORDINAL_SET_HANDLER, &slot);
	if (!NT_SUCCESS(status) || !slot) {
		app_log("guard: xboxkrnl.exe has no ordinal 0x%03X: 0x%08X", (unsigned)ORDINAL_SET_HANDLER, (unsigned)status);
		return false;
	}
	// Passed as both arguments, as xsdk's probe passed it and was called.
	const SetHandler set = (SetHandler)slot;
	const uint32_t address = (uint32_t)(uintptr_t)on_fault;
	const uint32_t result = set(address, address);
	if (result != 0)
		app_log("guard: the kernel answered 0x%08X to the fault handler", (unsigned)result);
	return result == 0;
}

// The run's record on disk, written whole each time.
static void write_beat(bool ended, double now, double stood)
{
	GuardBeat beat;
	memset(&beat, 0, sizeof beat);
	beat.ended = ended;
	beat.seconds = (uint32_t)(now - started);
	beat.frames = state.frames;
	beat.stage = state.stage;
	beat.stood_tenths = (uint32_t)(stood * 10.0);
	beat.guide_open = state.guide;
	beat.free_mb = guard_free_mb();
	beat.lowest_mb = state.lowest_mb;
	beat.height_km = state.height_km;
	beat.showing = state.showing;
	guard_beat_seal(&beat);
	if (files_keep(BEAT_PATH, (const uint8_t *)&beat, sizeof beat))
		state.beats = state.beats + 1;
}

// A line at the end of guard.log, which is kept from run to run; started again once it is long.
static void keep_line(const char *line)
{
	size_t old_bytes = 0;
	uint8_t *const old = files_read(LOG_PATH, LOG_KEPT_BYTES, &old_bytes);
	if (!old)
		old_bytes = 0;
	char stamp[64] = "";
	const time_t utc = time(NULL);
	struct tm when;
	if (gmtime_r(&utc, &when))
		(void)strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M UTC by the console's clock: ", &when);
	const size_t new_bytes = old_bytes + strlen(stamp) + strlen(line) + 2;
	char *const whole = malloc(new_bytes + 1);
	if (whole) {
		if (old_bytes)
			memcpy(whole, old, old_bytes);
		const int written = snprintf(whole + old_bytes, new_bytes + 1 - old_bytes, "%s%s\r\n", stamp, line);
		if (written > 0)
			(void)files_keep(LOG_PATH, (const uint8_t *)whole, old_bytes + (size_t)written);
		free(whole);
	}
	free(old);
}

// What the run before left: the guard's own word if it started this one, else its record on disk.
static void read_before(void)
{
	static uint8_t data[GUARD_CARRY_MAX];
	static char line[GUARD_LINE_MAX];
	const size_t size = xsdk_launch_data(data, sizeof data);
	was_resumed = size >= sizeof resumed && guard_carry_read(&resumed, data, size);
	if (was_resumed) {
		(void)guard_carry_describe(line, sizeof line, &resumed);
		app_log("guard: %s", line);
		keep_line(line);
		if (guard_carry_callers(line, sizeof line, &resumed) > 0) {
			app_log("guard: %s", line);
			keep_line(line);
		}
		return;
	}
	if (size != 0)
		app_log("guard: launched with %u bytes that aren't the guard's", (unsigned)size);
	size_t beat_bytes = 0;
	uint8_t *const bytes = files_read(BEAT_PATH, sizeof(GuardBeat), &beat_bytes);
	GuardBeat beat;
	if (bytes && guard_beat_read(&beat, bytes, beat_bytes) && !beat.ended) {
		(void)guard_beat_describe(line, sizeof line, &beat);
		app_log("guard: %s", line);
		keep_line(line);
	}
	free(bytes);
}

static void *watch(void *context)
{
	(void)context;
	// The drawing thread's core has a second hardware thread, which nothing else of the app's is on.
	const NTSTATUS status = xsdk_thread_move(drawing_hardware_thread ^ 1);
	if (!NT_SUCCESS(status))
		app_log("guard: xsdk_thread_move failed for the watch: 0x%08X", (unsigned)status);
	uint32_t marks_seen = state.marks;
	double moved_at = seconds_now();
	double beat_at = moved_at - BEAT_SECONDS + 1.0;
	bool said = false;
	while (!state.stop) {
		(void)xsdk_thread_sleep(TICK_MS);
		const double now = seconds_now();
		note_memory();
		const uint32_t marks = state.marks;
		if (marks != marks_seen) {
			marks_seen = marks;
			moved_at = now;
			said = false;
		}
		const double stood = now - moved_at;
		state.stood_tenths = (uint32_t)(stood * 10.0);
		const GuardStage stage = (GuardStage)state.stage;
		// A drawing thread that stands can't say whether the Guide is open, so the watch asks XAM in its place,
		// unless asking is where it stands.
		const bool stands = stood >= GUARD_SAY_SECONDS && stage != GUARD_STARTING && stage != GUARD_ENDED;
		const bool guide_open = stands && stage != GUARD_INPUT ? xsdk_system_ui_open() : state.guide != 0;
		if (state.waiting == 2 && !guide_open)
			start_again(state.waiting_reason, state.waiting_callers, state.waiting_caller_count);
		const GuardVerdict verdict = guard_judge(stage, stood, guide_open, said);
		if (verdict == GUARD_SAY) {
			said = true;
			state.said = state.said + 1;
			xsdk_log_write("guard: the drawing thread has been %s for %u.%u s, in frame %u; %u MB free%s",
				guard_stage_name(stage), (unsigned)(stood * 10.0) / 10, (unsigned)(stood * 10.0) % 10,
				(unsigned)state.frames, (unsigned)guard_free_mb(), guide_open ? "; the Guide is open" : "");
		} else if (verdict == GUARD_RESTART) {
			static char reason[GUARD_REASON_MAX];
			(void)snprintf(reason, sizeof reason, "the picture stood still for %u s, the drawing thread %s in frame %u",
				(unsigned)stood, guard_stage_name(stage), (unsigned)state.frames);
			start_again(reason, NULL, 0);
		} else if (verdict == GUARD_END) {
			xsdk_log_write("guard: the app has been ending for %u s, so the guard ends it", (unsigned)stood);
			xsdk_log_close();
			sound_out_cut();
			XamLoaderTerminateTitle();
			park();
		}
		// The record is written while all is well: a write asks for memory, which a stopped thread may hold.
		if (!said && now - beat_at >= BEAT_SECONDS) {
			beat_at = now;
			write_beat(false, now, stood);
		}
	}
	return NULL;
}

void guard_start(void)
{
	started = seconds_now();
	drawing_hardware_thread = xsdk_thread_hardware_thread();
	drawing_stack_base = stack_base();
	// XAM launches a title by game: and its name (xsdk:docs/HARDWARE.md, "XAM's sockets and loader").
	const char *const image = ExLoadedImageName ? ExLoadedImageName : "";
	const char *name = image;
	for (const char *c = image; *c; c++) {
		if (*c == '\\' || *c == '/' || *c == ':')
			name = c + 1;
	}
	(void)snprintf(image_path, sizeof image_path, "game:\\%s", name[0] ? name : "default.xex");
	// The first call starts XAM's notifications, which say whether the Guide is open.
	(void)xsdk_system_ui_open();
	note_memory();
	read_before();
	handler_set = set_handler();
	app_check("guard: the kernel took the handler for the app's faults", handler_set);
	watching = pthread_create(&watch_thread, NULL, watch, NULL) == 0;
	if (!watching)
		app_log("guard: pthread_create failed, so no frame is watched");
	app_log("guard: a fault of the app's own, or a frame that stands for %u s, starts %s again where it was; %u MB "
		"are free", (unsigned)GUARD_RESTART_SECONDS, image_path, (unsigned)guard_free_mb());
}

bool guard_resumed(GuardCarry *carry)
{
	if (was_resumed)
		*carry = resumed;
	return was_resumed;
}

void guard_mark(GuardStage stage)
{
	state.stage = stage;
	state.marks = state.marks + 1;
	if (stage == GUARD_INPUT)
		state.frames = state.frames + 1;
}

void guard_frame(bool guide_open, const GuardPlace *place, uint32_t height_km, uint32_t showing)
{
	state.guide = guide_open;
	state.height_km = height_km;
	state.showing = showing;
	state.place_turn = state.place_turn + 1;
	state.place = *place;
	state.place_turn = state.place_turn + 1;
}

void guard_restart(const char *reason)
{
	if (xsdk_system_ui_open()) {
		app_log("guard: the Guide is open, so the app isn't started again: %s", reason);
		return;
	}
	start_again(reason, NULL, 0);
}

void guard_stop(void)
{
	guard_mark(GUARD_ENDED);
	state.stop = 1;
	if (watching)
		(void)pthread_join(watch_thread, NULL);
	watching = false;
	write_beat(true, seconds_now(), 0.0);
}

void guard_counts(GuardCounts *counts)
{
	*counts = (GuardCounts){
		.handler_set = handler_set,
		.said = state.said,
		.passed_on = state.passed_on,
		.beats = state.beats,
		.free_mb = guard_free_mb(),
		.lowest_mb = state.lowest_mb,
	};
}

void guard_try_fault(void)
{
	// Read where the compiler can't see that it is no address.
	static volatile uintptr_t nowhere;
	app_log("guard: trying a store to no address, which the guard should answer by starting the app again");
	*(volatile uint32_t *)nowhere = 1;
}

void guard_try_stall(void)
{
	app_log("guard: trying a frame that never ends, which the guard should answer by starting the app again");
	park();
}
