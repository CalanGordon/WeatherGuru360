#include "sound_out.h"

#include <pthread.h>
#include <string.h>
#include <time.h>

#include "xsdk/audio.h"
#include "xsdk/kernel.h"

#include "app_log.h"
#include "threads.h"

_Static_assert((int)SOUND_FRAME_FLOATS == (int)XSDK_AUDIO_FRAME_FLOATS, "a frame is the driver's");
_Static_assert((int)SOUND_RATE_HZ == (int)XSDK_AUDIO_RATE_HZ, "the rate is the driver's");

enum {
	// The hardware thread the feeder moves to, off the drawing thread's core (src/threads.h).
	FEEDER_THREAD = 1,
	// A wait for the driver to take a frame gives up after this, to try again.
	FEED_WAIT_MS = 100,
	// Frames queued ahead of the one playing: 64 ms, as the feeder shares its hardware thread with a loader.
	FRAMES_AHEAD = 12,
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static SoundScene wanted;
static SoundBank bank;
static Sound *sound;
static pthread_t feeder;
static bool feeding;
static uint32_t opened;
static uint32_t longest_mix_us;
// The loudest sample mixed, as a float's bits: the builtins that share a number between threads take whole ones.
static uint32_t peak_bits;

static uint64_t microseconds(void)
{
	struct timespec now;
	(void)clock_gettime(CLOCK_MONOTONIC, &now);
	return (uint64_t)now.tv_sec * 1000000 + (uint64_t)now.tv_nsec / 1000;
}

static void *feed(void *context)
{
	(void)context;
	threads_move(FEEDER_THREAD, "the sound's thread");
	static float mixed[SOUND_FRAME_FLOATS];
	for (;;) {
		float *frame = NULL;
		const NTSTATUS status = xsdk_audio_next_frame(FEED_WAIT_MS, &frame);
		if (status == STATUS_IO_TIMEOUT)
			continue;
		if (status != STATUS_SUCCESS)
			return NULL;
		pthread_mutex_lock(&lock);
		const SoundScene scene = wanted;
		pthread_mutex_unlock(&lock);
		const uint64_t before = microseconds();
		sound_mix(sound, &scene, mixed);
		// The driver's frames are memory of its own, written a word at a time.
		volatile float *const out = frame;
		for (uint32_t i = 0; i < SOUND_FRAME_FLOATS; i++)
			out[i] = mixed[i];
		xsdk_audio_queue_frame();
		const uint32_t took = (uint32_t)(microseconds() - before);
		if (took > __atomic_load_n(&longest_mix_us, __ATOMIC_RELAXED))
			__atomic_store_n(&longest_mix_us, took, __ATOMIC_RELAXED);
		const float loudest = sound_peak(sound);
		uint32_t bits;
		memcpy(&bits, &loudest, sizeof bits);
		__atomic_store_n(&peak_bits, bits, __ATOMIC_RELAXED);
	}
}

bool sound_out_start(const void *bank_file, size_t bank_bytes)
{
	if (feeding)
		return true;
	if (!sound_bank_open(&bank, bank_file, bank_bytes)) {
		app_log("sound: the sounds built in aren't as they were made, so the engine is made of sums alone");
		(void)sound_bank_open(&bank, NULL, 0);
	}
	sound = sound_create(&bank);
	if (!sound) {
		app_log("sound: no memory for the mixer, so there is no sound");
		return false;
	}
	const NTSTATUS status = xsdk_audio_open(FRAMES_AHEAD);
	if (!NT_SUCCESS(status)) {
		app_log("sound: xsdk_audio_open failed: 0x%08X, so there is no sound", (unsigned)status);
		sound_free(sound);
		sound = NULL;
		return false;
	}
	__atomic_store_n(&opened, 1, __ATOMIC_RELEASE);
	if (pthread_create(&feeder, NULL, feed, NULL) != 0) {
		app_log("sound: the thread that feeds the driver didn't start, so there is no sound");
		sound_out_cut();
		sound_free(sound);
		sound = NULL;
		return false;
	}
	feeding = true;
	return true;
}

void sound_out_set(const SoundScene *scene)
{
	pthread_mutex_lock(&lock);
	wanted = *scene;
	pthread_mutex_unlock(&lock);
}

void sound_out_stats(SoundOutStats *stats)
{
	memset(stats, 0, sizeof *stats);
	stats->open = feeding;
	if (!feeding)
		return;
	XsdkAudioStats driver;
	xsdk_audio_stats(&driver);
	stats->played = driver.played;
	stats->silent = driver.silent;
	stats->longest_wait_us = driver.longest_wait_us;
	stats->longest_mix_us = __atomic_load_n(&longest_mix_us, __ATOMIC_RELAXED);
	const uint32_t bits = __atomic_load_n(&peak_bits, __ATOMIC_RELAXED);
	memcpy(&stats->peak, &bits, sizeof bits);
	XsdkAudioSpeakers speakers = XSDK_AUDIO_SPEAKERS_STEREO;
	stats->surround = NT_SUCCESS(xsdk_audio_speakers(&speakers)) && speakers == XSDK_AUDIO_SPEAKERS_SURROUND;
}

void sound_out_cut(void)
{
	if (__atomic_exchange_n(&opened, 0, __ATOMIC_ACQ_REL))
		(void)xsdk_audio_close();
}

void sound_out_stop(void)
{
	if (!feeding)
		return;
	sound_out_cut();
	(void)pthread_join(feeder, NULL);
	feeding = false;
	sound_free(sound);
	sound = NULL;
}
