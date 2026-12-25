// The car's sound on the console: a thread that feeds the kernel's audio driver through xsdk with what
// src/sound.c mixes, a frame of 256 samples every 5.3 ms.
#ifndef APP_SOUND_OUT_H
#define APP_SOUND_OUT_H

#include <stdbool.h>
#include <stdint.h>

#include "sound.h"

typedef struct {
	bool open;
	// Frames the driver took of the mixer's, and frames it got as silence because none was ready: each of
	// those is a gap that is heard.
	uint32_t played;
	uint32_t silent;
	// The longest a frame's mixing took, microseconds, of the 5,333 there are.
	uint32_t longest_mix_us;
	// The longest the driver waited for a frame, microseconds.
	uint32_t longest_wait_us;
	// The loudest sample mixed, 1 being the most the driver takes.
	float peak;
	bool surround;
} SoundOutStats;

// Opens the driver and starts the thread, over a bank of sounds.bin's clips. False, with a line in the log, if
// the console gives no sound; the app goes on without.
bool sound_out_start(const void *bank_file, size_t bank_bytes);
// What should be heard from now on.
void sound_out_set(const SoundScene *scene);
void sound_out_stats(SoundOutStats *stats);
// Closes the driver and ends the thread.
void sound_out_stop(void);
// Closes the driver and nothing more, with no lock taken and no memory asked for: for the guard, before it
// starts the app again, as a driver left with a title's callback may call it after the title has gone.
void sound_out_cut(void);

#endif
