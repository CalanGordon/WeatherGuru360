// The car's sound, with no xsdk call in it: what should be heard of a car that is driven, mixed 256 samples at
// a time as the console's audio driver takes them (xsdk:include/xsdk/audio.h), six channels at 48 kHz. The
// engine is recordings of a real one at steady speeds, each played faster or slower to the speed the engine
// turns at and faded into the next (sounds.bin, which tools/sounds.c makes on GitHub's machine); the road under
// the tyres, the wind, a tyre that slides, a wall scraped along and a thump are made here of noise, and so are
// the vehicles of the traffic that pass. src/sound_out.c feeds the driver on a thread of its own.
#ifndef APP_SOUND_H
#define APP_SOUND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// sounds.bin, every number big-endian:
//
//     "WGS1"
//     u32 clips
//     clips x { u32 use, u32 rpm, u32 rate in Hz, u32 samples, u32 where its samples start, in bytes from the
//               file's start, u32 the sample its loop starts at }
//     the samples, i16 each, one channel
//
// A clip that loops does so from its loop's start to its end, whose samples meet with no step between.
#define SOUND_MAGIC "WGS1"

enum {
	SOUND_RATE_HZ = 48000,
	SOUND_FRAME_SAMPLES = 256,
	SOUND_CHANNELS = 6,
	SOUND_FRAME_FLOATS = SOUND_CHANNELS * SOUND_FRAME_SAMPLES,
	SOUND_HEADER_BYTES = 8,
	SOUND_CLIP_BYTES = 24,
	SOUND_CLIPS_MAX = 32,
	// The vehicles of the traffic heard at once, the nearest.
	SOUND_PASSERS_MAX = 4,
};

// What a clip is for.
typedef enum {
	// The engine at a steady speed, pulling; the same with the throttle shut.
	SOUND_USE_ENGINE_ON,
	SOUND_USE_ENGINE_OFF,
	// A tyre that slides, a loop.
	SOUND_USE_SKID,
	// Played once: the engine started, a thump.
	SOUND_USE_START,
	SOUND_USE_THUMP,
	SOUND_USES,
} SoundUse;

typedef struct {
	SoundUse use;
	float rpm;
	float rate_hz;
	uint32_t count;
	uint32_t loop_from;
	// Big-endian, in the file.
	const uint8_t *samples;
} SoundClip;

typedef struct {
	SoundClip clips[SOUND_CLIPS_MAX];
	uint32_t clip_count;
} SoundBank;

// Reads sounds.bin, which it points into. False if it is cut short or isn't one. A NULL file gives a bank with
// no clips, with which the engine is made of sums alone.
bool sound_bank_open(SoundBank *bank, const void *file, size_t size_bytes);

// One of the traffic's vehicles near the listener.
typedef struct {
	// Which vehicle, so that its sound goes on as its own while the list changes about it.
	uint32_t id;
	// How far off, metres; which side, -1 the left to 1 the right, and -1 behind to 1 ahead.
	float away_m;
	float side;
	float ahead;
	// How fast it goes, metres a second, and how fast it comes nearer, away under 0.
	float speed_ms;
	float nearing_ms;
	// How heavy it sounds: 0 a car, 1 a truck or a bus.
	float heavy;
} SoundPasser;

// What should be heard now. The drawing thread says, a frame at a time; the mixer goes there smoothly.
typedef struct {
	// Whether a car is driven; without one, silence.
	bool car;
	// The engine (src/motor.h): turns a minute, how far the throttle is open, how hard it pulls or is held back.
	float rpm;
	float throttle;
	float load;
	// How fast the car goes over the ground, metres a second, either way.
	float speed_ms;
	// 0 to 1: how much its tyres slide, and how hard it scrapes along something.
	float squeal;
	float scrape;
	// Counts up with each thump, and how hard the last was, 0 to 1; counts up each time the engine is started.
	uint32_t thumps;
	float thump;
	uint32_t starts;
	// 0 to 1: how far off the listener is, from beside the car to high over it.
	float far;
	SoundPasser passers[SOUND_PASSERS_MAX];
	uint32_t passer_count;
} SoundScene;

typedef struct Sound Sound;

// A mixer over a bank, from malloc; NULL without memory.
Sound *sound_create(const SoundBank *bank);
void sound_free(Sound *sound);
// Fills a frame: SOUND_FRAME_SAMPLES of each channel, a channel after another, in the order front left, front
// right, centre, low, back left, back right, each -1 to 1.
void sound_mix(Sound *sound, const SoundScene *scene, float frame[SOUND_FRAME_FLOATS]);
// The loudest sample the mixer has made, before it was held to -1 to 1, and how many it has made.
float sound_peak(const Sound *sound);
uint64_t sound_made(const Sound *sound);

#endif
