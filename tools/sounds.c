// Makes sounds.bin, the car's sounds (src/sound.h), of recordings: a set of an engine at steady speeds, a
// tyre that slides, an engine started and a hit. It runs on GitHub's machine as the build does, on files
// the build fetches, each held to its SHA-256 (tools/sounds.sha256):
//
//     sounds <folder> <sounds.bin>
//
// The folder holds engine_1.wav to engine_7.wav, the engine at 1,000 to 7,000 turns a minute ("su-low" of
// Stunt Rally 3's engine sounds, by CryHam, CC BY 4.0: made with an engine simulator at steady speeds, and
// no recording of a car on a road), skid.wav ("Car tire squeal skid loop" by qubodup, CC BY 3.0, cut from a
// recording by audible-edge, CC0), start.wav ("Car engine start 01" by looneybits, CC0) and thump.wav
// (Stunt Rally 3's crash sound 02, by CryHam from Halleck's metal hits, CC BY 4.0).
//
// What is done to each is a change to it, which the licences ask to be said: every one is made one
// channel; an engine's is cut to two and a half seconds that hold a whole number of the engine's rounds
// and that run into their own start with no step, and made as loud as the others; the tyre's is halved to
// 48,000 samples a second and cut to a loop the same way; the start has the silence before it taken off;
// the hit has its ring taken down, as a car's body thuds where a sheet of metal clangs.
//
// The tool fails, and the build with it, if a file isn't sound of the kind it is taken to be: an engine's
// that doesn't repeat every two turns at the speed its name gives, a loop whose end steps to its start, or
// a bank the app's own mixer makes no sound of.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/sound.h"

enum {
	ENGINES = 7,
	PATH_MAX_BYTES = 1024,
	FILE_MOST_BYTES = 8 * 1024 * 1024,
	// The taps of the filter a sound is halved through.
	HALF_TAPS = 47,
};

typedef struct {
	float *samples;
	uint32_t count;
	uint32_t rate_hz;
} Wave;

static int failures;

static void fail(const char *what, const char *name)
{
	fprintf(stderr, "sounds: %s: %s\n", name, what);
	failures++;
}

static uint32_t le16(const uint8_t *at)
{
	return (uint32_t)at[0] | (uint32_t)at[1] << 8;
}

static uint32_t le32(const uint8_t *at)
{
	return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

// A WAV file as one channel of floats, -1 to 1: whole numbers of 8, 16, 24 or 32 bits or floats of 32, any
// number of channels, which are summed and halved.
static bool wave_read(const char *folder, const char *name, Wave *wave)
{
	memset(wave, 0, sizeof *wave);
	char path[PATH_MAX_BYTES];
	if (snprintf(path, sizeof path, "%s/%s", folder, name) >= (int)sizeof path) {
		fail("its path is too long", name);
		return false;
	}
	FILE *const file = fopen(path, "rb");
	if (!file) {
		fail("isn't there", name);
		return false;
	}
	uint8_t *const bytes = malloc(FILE_MOST_BYTES);
	const size_t size = bytes ? fread(bytes, 1, FILE_MOST_BYTES, file) : 0;
	fclose(file);
	if (!bytes || size < 44 || size == FILE_MOST_BYTES || memcmp(bytes, "RIFF", 4) != 0 ||
		memcmp(bytes + 8, "WAVE", 4) != 0) {
		fail("isn't a WAV file of under 8 MB", name);
		free(bytes);
		return false;
	}
	uint32_t tag = 0;
	uint32_t channels = 0;
	uint32_t bits = 0;
	const uint8_t *data = NULL;
	size_t data_bytes = 0;
	for (size_t at = 12; at + 8 <= size;) {
		const size_t chunk = le32(bytes + at + 4);
		const uint8_t *const body = bytes + at + 8;
		const size_t left = size - at - 8;
		if (memcmp(bytes + at, "fmt ", 4) == 0 && chunk >= 16 && left >= 16) {
			tag = le16(body);
			channels = le16(body + 2);
			wave->rate_hz = le32(body + 4);
			bits = le16(body + 14);
			// The long form of the header, with the kind of sample further in.
			if (tag == 0xFFFE && chunk >= 26 && left >= 26)
				tag = le16(body + 24);
		} else if (memcmp(bytes + at, "data", 4) == 0) {
			data = body;
			data_bytes = chunk < left ? chunk : left;
			break;
		}
		at += 8 + chunk + (chunk & 1);
	}
	const bool whole = tag == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
	const bool floats = tag == 3 && bits == 32;
	if (!data || !(whole || floats) || channels < 1 || channels > 8 || wave->rate_hz < 8000 ||
		wave->rate_hz > 192000) {
		fail("isn't sound this reads: whole numbers of 8 to 32 bits or floats, at 8 to 192 kHz", name);
		free(bytes);
		return false;
	}
	const uint32_t each = bits / 8;
	wave->count = (uint32_t)(data_bytes / ((size_t)each * channels));
	wave->samples = malloc(((size_t)wave->count + 1) * sizeof wave->samples[0]);
	if (!wave->samples || wave->count < 64) {
		fail("has no sound in it", name);
		free(bytes);
		return false;
	}
	for (uint32_t i = 0; i < wave->count; i++) {
		float sum = 0.0f;
		for (uint32_t channel = 0; channel < channels; channel++) {
			const uint8_t *const at = data + ((size_t)i * channels + channel) * each;
			if (floats) {
				const uint32_t word = le32(at);
				float value;
				memcpy(&value, &word, sizeof value);
				sum += value;
			} else if (bits == 8) {
				sum += ((float)at[0] - 128.0f) / 128.0f;
			} else if (bits == 16) {
				sum += (float)(int16_t)le16(at) / 32768.0f;
			} else if (bits == 24) {
				const int32_t value = (int32_t)(le16(at) | (uint32_t)at[2] << 16);
				sum += (float)(value >= 0x800000 ? value - 0x1000000 : value) / 8388608.0f;
			} else {
				sum += (float)(int32_t)le32(at) / 2147483648.0f;
			}
		}
		wave->samples[i] = sum / (float)channels;
	}
	free(bytes);
	return true;
}

static void wave_free(Wave *wave)
{
	free(wave->samples);
	memset(wave, 0, sizeof *wave);
}

// Half as many samples a second, with what the fewer can't hold taken out first: a sinc of a quarter of
// the rate under a window.
static bool wave_halve(Wave *wave)
{
	float taps[HALF_TAPS];
	const int middle = HALF_TAPS / 2;
	float sum = 0.0f;
	for (int i = 0; i < HALF_TAPS; i++) {
		const float x = (float)(i - middle);
		const float sinc = i == middle ? 0.5f : sinf(3.14159265f * 0.5f * x) / (3.14159265f * x);
		const float window = 0.54f + 0.46f * cosf(3.14159265f * x / (float)(middle + 1));
		taps[i] = sinc * window;
		sum += taps[i];
	}
	const uint32_t count = wave->count / 2;
	float *const out = malloc(((size_t)count + 1) * sizeof out[0]);
	if (!out)
		return false;
	for (uint32_t i = 0; i < count; i++) {
		float value = 0.0f;
		for (int tap = 0; tap < HALF_TAPS; tap++) {
			const int64_t at = (int64_t)i * 2 + tap - middle;
			if (at >= 0 && at < (int64_t)wave->count)
				value += wave->samples[at] * taps[tap];
		}
		out[i] = value / sum;
	}
	free(wave->samples);
	wave->samples = out;
	wave->count = count;
	wave->rate_hz /= 2;
	return true;
}

// What is over `hz` taken down, twelve decibels an octave (a biquad, as the Audio EQ Cookbook has it).
static void wave_low_pass(Wave *wave, float hz)
{
	const float turn = 2.0f * 3.14159265f * hz / (float)wave->rate_hz;
	const float alpha = sinf(turn) / (2.0f * 0.7071f);
	const float a0 = 1.0f + alpha;
	const float b0 = (1.0f - cosf(turn)) * 0.5f / a0;
	const float b1 = (1.0f - cosf(turn)) / a0;
	const float a1 = -2.0f * cosf(turn) / a0;
	const float a2 = (1.0f - alpha) / a0;
	float in1 = 0.0f;
	float in2 = 0.0f;
	float out1 = 0.0f;
	float out2 = 0.0f;
	for (uint32_t i = 0; i < wave->count; i++) {
		const float in = wave->samples[i];
		const float out = b0 * in + b1 * in1 + b0 * in2 - a1 * out1 - a2 * out2;
		in2 = in1;
		in1 = in;
		out2 = out1;
		out1 = out;
		wave->samples[i] = out;
	}
}

static float wave_rms(const Wave *wave)
{
	double sum = 0.0;
	for (uint32_t i = 0; i < wave->count; i++)
		sum += (double)wave->samples[i] * wave->samples[i];
	return (float)sqrt(sum / (double)(wave->count ? wave->count : 1));
}

static float wave_peak(const Wave *wave)
{
	float peak = 0.0f;
	for (uint32_t i = 0; i < wave->count; i++)
		peak = fmaxf(peak, fabsf(wave->samples[i]));
	return peak;
}

// As loud as `rms` on the whole, and no sample over `peak`.
static void wave_level(Wave *wave, float rms, float peak)
{
	const float now = wave_rms(wave);
	const float most = wave_peak(wave);
	if (now < 1e-6f || most < 1e-6f)
		return;
	const float gain = fminf(rms / now, peak / most);
	for (uint32_t i = 0; i < wave->count; i++)
		wave->samples[i] *= gain;
}

// The silence before the sound taken off, but for two thousandths of a second, and both ends faded.
static void wave_trim(Wave *wave, float fade_in_s, float fade_out_s)
{
	const float quiet = 0.01f * wave_peak(wave);
	uint32_t first = 0;
	while (first + 1 < wave->count && fabsf(wave->samples[first]) < quiet)
		first++;
	const uint32_t lead = wave->rate_hz / 500;
	first = first > lead ? first - lead : 0;
	uint32_t last = wave->count;
	while (last > first + 64 && fabsf(wave->samples[last - 1]) < quiet)
		last--;
	memmove(wave->samples, wave->samples + first, (size_t)(last - first) * sizeof wave->samples[0]);
	wave->count = last - first;
	const uint32_t in = (uint32_t)(fade_in_s * (float)wave->rate_hz);
	const uint32_t out = (uint32_t)(fade_out_s * (float)wave->rate_hz);
	for (uint32_t i = 0; i < in && i < wave->count; i++)
		wave->samples[i] *= (float)i / (float)in;
	for (uint32_t i = 0; i < out && i < wave->count; i++)
		wave->samples[wave->count - 1 - i] *= (float)i / (float)out;
}

// How alike a stretch of a sound is to the stretch `lag` samples on, 1 for the same and 0 for nothing alike.
static float alike(const Wave *wave, uint32_t from, uint32_t lag, uint32_t count)
{
	double both = 0.0;
	double one = 0.0;
	double other = 0.0;
	for (uint32_t i = from; i < from + count; i++) {
		both += (double)wave->samples[i] * wave->samples[i + lag];
		one += (double)wave->samples[i] * wave->samples[i];
		other += (double)wave->samples[i + lag] * wave->samples[i + lag];
	}
	return one * other > 0.0 ? (float)(both / sqrt(one * other)) : 0.0f;
}

// A loop cut out of a sound: `seconds` of it from `from_s` in, or the whole number of `period`s of samples
// nearest that where the sound repeats, its first `fade_s` taken over from what followed its end, so that
// the end runs into the start as the sound ran on. The two are added by how alike they are, so the loop is
// as loud there as anywhere. Gives how alike they were.
static bool wave_loop(const Wave *in, float from_s, float seconds, double period, float fade_s, Wave *out,
	float *likeness)
{
	memset(out, 0, sizeof *out);
	const uint32_t from = (uint32_t)(from_s * (float)in->rate_hz);
	const uint32_t fade = (uint32_t)(fade_s * (float)in->rate_hz);
	uint32_t length = (uint32_t)(seconds * (float)in->rate_hz);
	if (period > 0.0)
		length = (uint32_t)(floor((double)length / period + 0.5) * period + 0.5);
	// Whatever length near that the sound comes round to itself best at.
	const uint32_t reach = period > 0.0 ? (uint32_t)(period * 0.02) + 2 : in->rate_hz / 200;
	if (length < 4 * fade || (uint64_t)from + length + reach + fade + 1 >= in->count)
		return false;
	float best = -2.0f;
	uint32_t best_length = length;
	for (uint32_t candidate = length - reach; candidate <= length + reach; candidate++) {
		const float value = alike(in, from, candidate, fade);
		if (value > best) {
			best = value;
			best_length = candidate;
		}
	}
	length = best_length;
	*likeness = best;
	out->samples = malloc(((size_t)length + 1) * sizeof out->samples[0]);
	if (!out->samples)
		return false;
	out->count = length;
	out->rate_hz = in->rate_hz;
	const float same = fmaxf(best, 0.0f);
	for (uint32_t i = 0; i < length; i++) {
		const float own = in->samples[from + i];
		if (i >= fade) {
			out->samples[i] = own;
			continue;
		}
		const float share = (float)i / (float)fade;
		const float after = in->samples[from + length + i];
		const float a = share;
		const float b = 1.0f - share;
		out->samples[i] = (own * a + after * b) / sqrtf(a * a + b * b + 2.0f * a * b * same);
	}
	return true;
}

// The step from a loop's last sample to its first, against the greatest step between two of its samples.
static bool loop_meets(const Wave *loop, const char *name)
{
	float most = 0.0f;
	for (uint32_t i = 1; i < loop->count; i++)
		most = fmaxf(most, fabsf(loop->samples[i] - loop->samples[i - 1]));
	const float step = fabsf(loop->samples[0] - loop->samples[loop->count - 1]);
	printf("sounds: %s: a loop of %.2f s, its end to its start a step of %.4f, the greatest inside it %.4f\n", name,
		(double)loop->count / loop->rate_hz, (double)step, (double)most);
	if (step > most) {
		fail("its loop's end steps to its start", name);
		return false;
	}
	return true;
}

typedef struct {
	SoundUse use;
	uint32_t rpm;
	Wave wave;
} Made;

static void put32(FILE *file, uint32_t value)
{
	const uint8_t bytes[4] = { (uint8_t)(value >> 24), (uint8_t)(value >> 16), (uint8_t)(value >> 8), (uint8_t)value };
	fwrite(bytes, 1, sizeof bytes, file);
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: sounds <folder> <sounds.bin>\n");
		return 2;
	}
	const char *const folder = argv[1];
	static Made made[ENGINES + 3];
	uint32_t count = 0;

	// The engine: each speed's recording repeats every two turns of the crank, a round of the four cylinders.
	for (uint32_t n = 1; n <= ENGINES; n++) {
		char name[32];
		snprintf(name, sizeof name, "engine_%u.wav", (unsigned)n);
		Wave whole;
		if (!wave_read(folder, name, &whole))
			continue;
		const uint32_t rpm = n * 1000;
		const double period = 120.0 / (double)rpm * (double)whole.rate_hz;
		if (whole.count < 5 * whole.rate_hz) {
			fail("is under five seconds", name);
			wave_free(&whole);
			continue;
		}
		// Whether it is the speed its name gives: half a second of it against the same a round on.
		const uint32_t lag = (uint32_t)(period + 0.5);
		const float round = alike(&whole, whole.rate_hz, lag, whole.rate_hz / 2);
		Made *const one = &made[count];
		float likeness = 0.0f;
		if (!wave_loop(&whole, 1.0f, 2.5f, period, 0.04f, &one->wave, &likeness)) {
			fail("is too short for a loop", name);
			wave_free(&whole);
			continue;
		}
		wave_free(&whole);
		printf("sounds: %s: %u turns a minute, a round on %.3f alike, the loop's ends %.3f alike\n", name,
			(unsigned)rpm, (double)round, (double)likeness);
		if (round < 0.6f || likeness < 0.6f)
			fail("doesn't repeat every two turns at the speed its name gives", name);
		wave_level(&one->wave, 0.2f, 0.95f);
		if (!loop_meets(&one->wave, name))
			continue;
		one->use = SOUND_USE_ENGINE_ON;
		one->rpm = rpm;
		count++;
	}

	// A tyre that slides: noise, which never comes round, so the ends are added as two sounds are.
	{
		Wave whole;
		if (wave_read(folder, "skid.wav", &whole)) {
			while (whole.rate_hz > 48000 && wave_halve(&whole))
				;
			Made *const one = &made[count];
			float likeness = 0.0f;
			const float seconds = (float)whole.count / (float)whole.rate_hz;
			if (seconds < 1.5f || !wave_loop(&whole, 0.1f, seconds - 0.5f, 0.0, 0.12f, &one->wave, &likeness)) {
				fail("is too short for a loop", "skid.wav");
			} else {
				wave_level(&one->wave, 0.16f, 0.95f);
				if (loop_meets(&one->wave, "skid.wav")) {
					one->use = SOUND_USE_SKID;
					count++;
				}
			}
			wave_free(&whole);
		}
	}

	// The engine started, and a hit.
	static const struct {
		const char *name;
		SoundUse use;
		float low_pass_hz;
		float least_s;
		float most_s;
	} shots[] = {
		{ "start.wav", SOUND_USE_START, 0.0f, 0.5f, 4.0f },
		{ "thump.wav", SOUND_USE_THUMP, 1400.0f, 0.1f, 1.5f },
	};
	for (size_t i = 0; i < sizeof shots / sizeof shots[0]; i++) {
		Made *const one = &made[count];
		if (!wave_read(folder, shots[i].name, &one->wave))
			continue;
		while (one->wave.rate_hz > 48000 && wave_halve(&one->wave))
			;
		if (shots[i].low_pass_hz > 0.0f)
			wave_low_pass(&one->wave, shots[i].low_pass_hz);
		wave_trim(&one->wave, 0.002f, 0.03f);
		const float seconds = (float)one->wave.count / (float)one->wave.rate_hz;
		printf("sounds: %s: %.2f s at %u Hz\n", shots[i].name, (double)seconds, (unsigned)one->wave.rate_hz);
		if (seconds < shots[i].least_s || seconds > shots[i].most_s) {
			fail("isn't as long as what it is taken to be", shots[i].name);
			continue;
		}
		wave_level(&one->wave, 0.25f, 0.9f);
		one->use = shots[i].use;
		count++;
	}

	if (failures > 0 || count != ENGINES + 3) {
		fprintf(stderr, "sounds: %d failures, %u clips of %u\n", failures, (unsigned)count, (unsigned)(ENGINES + 3));
		return 1;
	}

	FILE *const file = fopen(argv[2], "wb");
	if (!file) {
		fprintf(stderr, "sounds: can't write %s\n", argv[2]);
		return 1;
	}
	fwrite(SOUND_MAGIC, 1, 4, file);
	put32(file, count);
	uint32_t offset = SOUND_HEADER_BYTES + count * SOUND_CLIP_BYTES;
	for (uint32_t i = 0; i < count; i++) {
		put32(file, (uint32_t)made[i].use);
		put32(file, made[i].rpm);
		put32(file, made[i].wave.rate_hz);
		put32(file, made[i].wave.count);
		put32(file, offset);
		put32(file, 0);
		offset += made[i].wave.count * 2;
	}
	for (uint32_t i = 0; i < count; i++) {
		for (uint32_t s = 0; s < made[i].wave.count; s++) {
			const long value = lrintf(fminf(fmaxf(made[i].wave.samples[s], -1.0f), 1.0f) * 32767.0f);
			const uint8_t bytes[2] = { (uint8_t)((uint32_t)value >> 8), (uint8_t)value };
			fwrite(bytes, 1, sizeof bytes, file);
		}
	}
	const bool written = !ferror(file);
	if (fclose(file) != 0 || !written) {
		fprintf(stderr, "sounds: writing %s failed\n", argv[2]);
		return 1;
	}

	// What was written, as the app reads it: a bank the mixer makes an engine of, and silence of none.
	FILE *const again = fopen(argv[2], "rb");
	uint8_t *const bank_file = malloc(offset);
	const size_t got = again && bank_file ? fread(bank_file, 1, offset, again) : 0;
	if (again)
		fclose(again);
	static SoundBank bank;
	if (got != offset || !sound_bank_open(&bank, bank_file, got) || bank.clip_count != count) {
		fprintf(stderr, "sounds: the file written isn't a bank the app reads\n");
		return 1;
	}
	Sound *const sound = sound_create(&bank);
	if (!sound) {
		fprintf(stderr, "sounds: no memory for a mixer\n");
		return 1;
	}
	static float frame[SOUND_FRAME_FLOATS];
	SoundScene scene = { .car = true, .rpm = 3400.0f, .throttle = 0.7f, .load = 0.6f, .speed_ms = 14.0f, .starts = 1 };
	double loud = 0.0;
	bool finite = true;
	const uint32_t frames = SOUND_RATE_HZ / SOUND_FRAME_SAMPLES;
	for (uint32_t f = 0; f < frames; f++) {
		// Up through the speeds, so every loop is played.
		scene.rpm = 900.0f + 5600.0f * (float)f / (float)frames;
		sound_mix(sound, &scene, frame);
		for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES; s++) {
			finite = finite && isfinite(frame[s]) && fabsf(frame[s]) <= 1.0f;
			loud += (double)frame[s] * frame[s];
		}
	}
	const double rms = sqrt(loud / (double)(frames * SOUND_FRAME_SAMPLES));
	const float peak = sound_peak(sound);
	sound_free(sound);
	printf("sounds: %u clips, %u KB; a second of the engine through the app's mixer: as loud as %.3f, its "
		"greatest %.2f\n",
		(unsigned)count, (unsigned)(offset / 1024), rms, (double)peak);
	if (!finite || rms < 0.02 || rms > 0.6) {
		fprintf(stderr, "sounds: the mixer makes of the bank nothing that is an engine heard\n");
		return 1;
	}
	free(bank_file);
	return 0;
}
