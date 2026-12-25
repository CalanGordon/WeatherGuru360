#include "sound.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "motor.h"

#define TWO_PI 6.28318530717958647692f

enum {
	ENGINE_LOOPS_MAX = 12,
	SHOTS_MAX = 4,
	// The noise of the road and the wind has a left and a right of its own.
	SIDES = 2,
};

// A filter of two poles with a low, a band and a high way out (Zavalishin's, which stays steady however its
// corner is moved).
typedef struct {
	float one;
	float two;
	float g;
	float k;
	float a1;
	float a2;
	float a3;
} Filter;

static void filter_set(Filter *filter, float hz, float q)
{
	const float g = tanf(TWO_PI * 0.5f * fminf(fmaxf(hz, 10.0f), 0.45f * SOUND_RATE_HZ) / SOUND_RATE_HZ);
	filter->g = g;
	filter->k = 1.0f / q;
	filter->a1 = 1.0f / (1.0f + g * (g + filter->k));
	filter->a2 = g * filter->a1;
	filter->a3 = g * filter->a2;
}

static inline float filter_low(Filter *filter, float in, float *band)
{
	const float v3 = in - filter->two;
	const float v1 = filter->a1 * filter->one + filter->a2 * v3;
	const float v2 = filter->two + filter->a2 * filter->one + filter->a3 * v3;
	filter->one = 2.0f * v1 - filter->one;
	filter->two = 2.0f * v2 - filter->two;
	if (band)
		*band = v1;
	return v2;
}

// Noise with as much in every octave, of white noise through three slow filters (Paul Kellet's).
typedef struct {
	float b0;
	float b1;
	float b2;
} Pink;

typedef struct {
	const SoundClip *clip;
	double at;
	float rpm;
	float gain;
} Loop;

typedef struct {
	const SoundClip *clip;
	double at;
	float gain;
} Shot;

typedef struct {
	uint32_t id;
	bool held;
	// Where its gains have got to, front left, front right, back left, back right, and where they go.
	float gain[4];
	float wanted[4];
	float hum_phase;
	float hum_hz;
	float hum;
	Pink pink;
	Filter tyres;
	float low;
} Passer;

struct Sound {
	const SoundBank *bank;
	Loop on[ENGINE_LOOPS_MAX];
	Loop off[ENGINE_LOOPS_MAX];
	uint32_t on_count;
	uint32_t off_count;
	const SoundClip *skid;
	const SoundClip *start;
	const SoundClip *thump_clip;
	double skid_at;
	Shot shots[SHOTS_MAX];

	// Where what is heard has got to, on its way to what the scene says.
	float heard;
	float rpm;
	float throttle;
	float load;
	float speed;
	float squeal;
	float scrape;
	float far;
	uint32_t thumps;
	uint32_t starts;
	bool told;

	uint32_t seed;
	Pink road_pink[SIDES];
	Filter road[SIDES];
	Filter tread[SIDES];
	Filter wind[SIDES];
	float gust;
	Filter engine_far;
	// The engine of sums, for a bank with no recordings of one.
	float crank;
	float pulse[4];
	Filter pipe[3];
	Filter intake;
	float rough;
	// A tyre that slides, of sums.
	float squeal_phase[2];
	float squeal_drift[2];
	Filter squeal_ring[2];
	Filter scrape_ring;
	float scrape_rough;
	// A thump of sums.
	float thump_left;
	float thump_phase;
	float thump_hard;
	Filter thump_crunch;
	Passer passers[SOUND_PASSERS_MAX];
	// What takes anything that doesn't change out of the sum, a side.
	float steady_in[SOUND_CHANNELS];
	float steady_out[SOUND_CHANNELS];
	float peak;
	uint64_t made;
};

static uint32_t get_u32(const uint8_t *at)
{
	return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
}

bool sound_bank_open(SoundBank *bank, const void *file, size_t size_bytes)
{
	memset(bank, 0, sizeof *bank);
	if (!file)
		return true;
	const uint8_t *const bytes = file;
	if (size_bytes < SOUND_HEADER_BYTES || memcmp(bytes, SOUND_MAGIC, 4) != 0)
		return false;
	const uint32_t count = get_u32(bytes + 4);
	if (count > SOUND_CLIPS_MAX || size_bytes < SOUND_HEADER_BYTES + (size_t)count * SOUND_CLIP_BYTES)
		return false;
	for (uint32_t i = 0; i < count; i++) {
		const uint8_t *const at = bytes + SOUND_HEADER_BYTES + (size_t)i * SOUND_CLIP_BYTES;
		SoundClip *const clip = &bank->clips[i];
		const uint32_t use = get_u32(at);
		const uint32_t samples = get_u32(at + 12);
		const uint32_t start = get_u32(at + 16);
		clip->use = (SoundUse)use;
		clip->rpm = (float)get_u32(at + 4);
		clip->rate_hz = (float)get_u32(at + 8);
		clip->count = samples;
		clip->loop_from = get_u32(at + 20);
		// A clip is long enough to be read four samples at a time, and all of it is in the file.
		if (use >= SOUND_USES || samples < 8 || clip->loop_from + 8 > samples || clip->rate_hz < 4000.0f ||
			clip->rate_hz > 96000.0f || start > size_bytes || (size_bytes - start) / 2 < samples) {
			memset(bank, 0, sizeof *bank);
			return false;
		}
		clip->samples = bytes + start;
	}
	bank->clip_count = count;
	return true;
}

static inline float clip_sample(const SoundClip *clip, uint32_t index)
{
	const uint8_t *const at = clip->samples + (size_t)index * 2;
	return (float)(int16_t)((uint16_t)at[0] << 8 | at[1]) * (1.0f / 32768.0f);
}

// A clip's value at a place between its samples, on the curve through the two about it that goes the way
// their neighbours do (Hermite's): a clip played slower or faster keeps its tone.
static inline float clip_at(const SoundClip *clip, double at, bool loops)
{
	const uint32_t whole = (uint32_t)at;
	const float share = (float)(at - (double)whole);
	const uint32_t span = clip->count - clip->loop_from;
	uint32_t index[4];
	for (uint32_t i = 0; i < 4; i++) {
		uint32_t place = whole + i;
		// The sample before the first is the first, or the loop's last.
		if (place == 0)
			place = loops ? clip->count - 1 : 0;
		else
			place--;
		if (place >= clip->count)
			place = loops ? clip->loop_from + (place - clip->count) % span : clip->count - 1;
		index[i] = place;
	}
	const float before = clip_sample(clip, index[0]);
	const float from = clip_sample(clip, index[1]);
	const float to = clip_sample(clip, index[2]);
	const float after = clip_sample(clip, index[3]);
	const float c1 = 0.5f * (to - before);
	const float c2 = before - 2.5f * from + 2.0f * to - 0.5f * after;
	const float c3 = 0.5f * (after - before) + 1.5f * (from - to);
	return ((c3 * share + c2) * share + c1) * share + from;
}

static void loops_of(Sound *sound, SoundUse use, Loop *loops, uint32_t *count)
{
	*count = 0;
	for (uint32_t i = 0; i < sound->bank->clip_count && *count < ENGINE_LOOPS_MAX; i++) {
		const SoundClip *const clip = &sound->bank->clips[i];
		if (clip->use != use || clip->rpm < 300.0f)
			continue;
		// In order of the speed each was recorded at.
		uint32_t at = *count;
		while (at > 0 && loops[at - 1].rpm > clip->rpm) {
			loops[at] = loops[at - 1];
			at--;
		}
		loops[at] = (Loop){ .clip = clip, .rpm = clip->rpm };
		(*count)++;
	}
}

Sound *sound_create(const SoundBank *bank)
{
	Sound *const sound = calloc(1, sizeof *sound);
	if (!sound)
		return NULL;
	sound->bank = bank;
	sound->seed = 0x9E3779B9u;
	sound->rpm = MOTOR_IDLE_RPM;
	loops_of(sound, SOUND_USE_ENGINE_ON, sound->on, &sound->on_count);
	loops_of(sound, SOUND_USE_ENGINE_OFF, sound->off, &sound->off_count);
	for (uint32_t i = 0; i < bank->clip_count; i++) {
		const SoundClip *const clip = &bank->clips[i];
		if (clip->use == SOUND_USE_SKID && !sound->skid)
			sound->skid = clip;
		if (clip->use == SOUND_USE_START && !sound->start)
			sound->start = clip;
		if (clip->use == SOUND_USE_THUMP && !sound->thump_clip)
			sound->thump_clip = clip;
	}
	return sound;
}

void sound_free(Sound *sound)
{
	free(sound);
}

float sound_peak(const Sound *sound)
{
	return sound->peak;
}

uint64_t sound_made(const Sound *sound)
{
	return sound->made;
}

static inline float noise(Sound *sound)
{
	uint32_t seed = sound->seed;
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	sound->seed = seed;
	return (float)(int32_t)seed * (1.0f / 2147483648.0f);
}

static inline float pink(Pink *state, float white)
{
	state->b0 = 0.99765f * state->b0 + white * 0.0990460f;
	state->b1 = 0.96300f * state->b1 + white * 0.2965164f;
	state->b2 = 0.57000f * state->b2 + white * 1.0526913f;
	return (state->b0 + state->b1 + state->b2 + white * 0.1848f) * 0.22f;
}

static float clamp(float value, float low, float high)
{
	return fminf(fmaxf(value, low), high);
}

// How much of the way to a value is gone in a frame, for something that takes `seconds` over most of it.
static float eases(float seconds)
{
	return 1.0f - expf(-(float)SOUND_FRAME_SAMPLES / (SOUND_RATE_HZ * seconds));
}

static void play(Sound *sound, const SoundClip *clip, float gain)
{
	Shot *quietest = &sound->shots[0];
	for (uint32_t i = 0; i < SHOTS_MAX; i++) {
		if (!sound->shots[i].clip) {
			quietest = &sound->shots[i];
			break;
		}
		if (sound->shots[i].gain < quietest->gain)
			quietest = &sound->shots[i];
	}
	*quietest = (Shot){ .clip = clip, .gain = gain };
}

// The gains of a set of the engine's recordings for a speed: the two it lies between, each as much as it is
// near, by sines so that the two together are as loud all the way; the others none.
static void loop_gains(const Loop *loops, uint32_t count, float rpm, float gains[ENGINE_LOOPS_MAX])
{
	for (uint32_t i = 0; i < count; i++)
		gains[i] = 0.0f;
	if (count == 0)
		return;
	uint32_t above = 0;
	while (above < count && loops[above].rpm <= rpm)
		above++;
	if (above == 0) {
		gains[0] = 1.0f;
	} else if (above == count) {
		gains[count - 1] = 1.0f;
	} else {
		const float share = (rpm - loops[above - 1].rpm) / (loops[above].rpm - loops[above - 1].rpm);
		gains[above - 1] = cosf(share * TWO_PI * 0.25f);
		gains[above] = sinf(share * TWO_PI * 0.25f);
	}
}

// A frame of a set of the engine's recordings, added to `out`, each as loud as `gains` has it times `level`.
static void loops_mix(Loop *loops, uint32_t count, const float gains[ENGINE_LOOPS_MAX], float level, float rpm_from,
	float rpm_to, float *out)
{
	const float ease = eases(0.03f);
	for (uint32_t i = 0; i < count; i++) {
		Loop *const loop = &loops[i];
		const float wanted = gains[i] * level;
		if (wanted < 1e-4f && loop->gain < 1e-4f) {
			loop->gain = 0.0f;
			continue;
		}
		const float gain_to = loop->gain + (wanted - loop->gain) * ease;
		const float gain_step = (gain_to - loop->gain) / SOUND_FRAME_SAMPLES;
		// Played as much faster as the engine turns faster than it did when this was recorded, within what
		// still sounds like it.
		const double rate = (double)loop->clip->rate_hz / SOUND_RATE_HZ / (double)loop->rpm;
		const double span = (double)(loop->clip->count - loop->clip->loop_from);
		float gain = loop->gain;
		for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES; s++) {
			const float rpm = rpm_from + (rpm_to - rpm_from) * (float)s / SOUND_FRAME_SAMPLES;
			out[s] += clip_at(loop->clip, loop->at, true) * gain;
			gain += gain_step;
			loop->at += rate * (double)clamp(rpm, loop->rpm * 0.55f, loop->rpm * 1.7f);
			if (loop->at >= (double)loop->clip->count)
				loop->at -= span;
		}
		loop->gain = gain_to;
	}
}

// The engine of sums: each cylinder's firing a pulse into the pipe, four to two turns, no two quite alike, the
// pipe a few places it rings at; and the air it draws in, a hiss that opens with the throttle.
static void engine_sums(Sound *sound, float rpm_from, float rpm_to, float throttle, float load, float *out)
{
	const float pull = clamp(load, 0.0f, 1.0f);
	const float back = clamp(-load, 0.0f, 1.0f);
	const float rpm = 0.5f * (rpm_from + rpm_to);
	filter_set(&sound->pipe[0], 95.0f + rpm * 0.011f, 2.2f);
	filter_set(&sound->pipe[1], 240.0f + rpm * 0.03f, 2.8f);
	filter_set(&sound->pipe[2], 620.0f + rpm * 0.07f, 1.6f);
	filter_set(&sound->intake, 380.0f + rpm * 0.16f, 1.1f);
	// Each cylinder a little its own, as no engine's are alike: it is what makes an engine rumble.
	static const float each[4] = { 1.0f, 0.86f, 1.08f, 0.93f };
	static const float late[4] = { 0.0f, 0.012f, -0.009f, 0.006f };
	const float hard = 0.32f + 0.68f * pull + 0.12f * back;
	for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES; s++) {
		const float now = rpm_from + (rpm_to - rpm_from) * (float)s / SOUND_FRAME_SAMPLES;
		// Two turns of the crank are one round of the four cylinders.
		sound->crank += now / 60.0f / 2.0f / SOUND_RATE_HZ;
		if (sound->crank >= 1.0f)
			sound->crank -= 1.0f;
		float pulses = 0.0f;
		for (uint32_t c = 0; c < 4; c++) {
			float turn = sound->crank - (float)c * 0.25f - late[c];
			turn -= floorf(turn);
			// A sharp rise and a fall over a seventh of the round, then the pipe's pull the other way.
			const float through = turn * 7.0f;
			const float push = through < 1.0f ? (1.0f - through) * (1.0f - through) * sinf(through * 3.1f) * 2.6f
				: through < 2.2f ? -0.16f * sinf((through - 1.0f) * 2.618f) : 0.0f;
			pulses += push * each[c];
		}
		sound->rough += (noise(sound) - sound->rough) * 0.004f;
		pulses *= hard * (1.0f + 2.5f * sound->rough);
		float band = 0.0f;
		float sum = filter_low(&sound->pipe[0], pulses, &band) * 0.55f + band * 0.5f;
		(void)filter_low(&sound->pipe[1], pulses, &band);
		sum += band * (0.34f + 0.3f * pull);
		(void)filter_low(&sound->pipe[2], pulses, &band);
		sum += band * (0.1f + 0.34f * pull);
		// The air drawn in hisses in time with the cylinders, the more the wider the throttle.
		float hiss = 0.0f;
		(void)filter_low(&sound->intake, noise(sound) * (0.5f + 0.5f * fabsf(pulses)), &hiss);
		sum += hiss * (0.03f + 0.2f * throttle);
		// Pulling hard it is driven a little past what is clean, which is its growl.
		sum *= 1.0f + 1.4f * pull;
		out[s] += (sum / (1.0f + fabsf(sum) * 0.6f)) * 0.62f;
	}
}

static void passers_set(Sound *sound, const SoundScene *scene)
{
	for (uint32_t v = 0; v < SOUND_PASSERS_MAX; v++)
		sound->passers[v].held = false;
	const uint32_t count = scene->car && scene->passer_count < SOUND_PASSERS_MAX ? scene->passer_count
		: scene->car ? SOUND_PASSERS_MAX : 0;
	for (uint32_t p = 0; p < count; p++) {
		const SoundPasser *const one = &scene->passers[p];
		Passer *voice = NULL;
		for (uint32_t v = 0; v < SOUND_PASSERS_MAX && !voice; v++)
			if (sound->passers[v].id == one->id && !sound->passers[v].held)
				voice = &sound->passers[v];
		// A vehicle not heard before takes the voice that is quietest and nobody's.
		if (!voice) {
			float quietest = 1e9f;
			for (uint32_t v = 0; v < SOUND_PASSERS_MAX; v++) {
				const Passer *const other = &sound->passers[v];
				const float loud = other->gain[0] + other->gain[1] + other->gain[2] + other->gain[3];
				if (!other->held && loud < quietest) {
					quietest = loud;
					voice = &sound->passers[v];
				}
			}
			if (!voice)
				continue;
			voice->id = one->id;
			memset(voice->gain, 0, sizeof voice->gain);
		}
		voice->held = true;
		const float away = fmaxf(one->away_m, 2.5f);
		const float fast = clamp(fabsf(one->speed_ms) / 16.0f, 0.0f, 1.6f);
		// As loud as it is near, a little less than by the square of how far, as a street gives sound back.
		const float loud = (0.25f + 0.75f * fast * sqrtf(fast)) * clamp(powf(7.0f / away, 1.7f), 0.0f, 1.0f) *
			(1.0f + 0.5f * one->heavy) * 0.08f;
		const float right = 0.5f + 0.5f * clamp(one->side, -1.0f, 1.0f);
		const float front = 0.5f + 0.5f * clamp(one->ahead, -1.0f, 1.0f);
		voice->wanted[0] = loud * sqrtf(1.0f - right) * sqrtf(front);
		voice->wanted[1] = loud * sqrtf(right) * sqrtf(front);
		voice->wanted[2] = loud * sqrtf(1.0f - right) * sqrtf(1.0f - front);
		voice->wanted[3] = loud * sqrtf(right) * sqrtf(1.0f - front);
		// What comes nearer is heard higher, and what goes lower.
		const float shift = 340.0f / (340.0f - clamp(one->nearing_ms, -45.0f, 45.0f));
		voice->hum_hz = (one->heavy > 0.5f ? 62.0f : 96.0f) * (0.8f + 0.5f * fast) * shift;
		voice->hum = 0.1f + 0.22f * one->heavy;
		// The air takes the high part of a sound that comes from far.
		filter_set(&voice->tyres, (700.0f + 1300.0f * fast) * shift * clamp(18.0f / away, 0.3f, 1.0f), 0.8f);
	}
	for (uint32_t v = 0; v < SOUND_PASSERS_MAX; v++)
		if (!sound->passers[v].held)
			memset(sound->passers[v].wanted, 0, sizeof sound->passers[v].wanted);
}

void sound_mix(Sound *sound, const SoundScene *scene, float frame[SOUND_FRAME_FLOATS])
{
	static const uint32_t fronts[SIDES] = { 0, 1 };
	static const uint32_t backs[SIDES] = { 4, 5 };
	memset(frame, 0, SOUND_FRAME_FLOATS * sizeof *frame);
	float *const out[SOUND_CHANNELS] = { frame, frame + SOUND_FRAME_SAMPLES, frame + 2 * SOUND_FRAME_SAMPLES,
		frame + 3 * SOUND_FRAME_SAMPLES, frame + 4 * SOUND_FRAME_SAMPLES, frame + 5 * SOUND_FRAME_SAMPLES };

	// Where everything was, and where it gets to in this frame.
	const float heard_from = sound->heard;
	const float rpm_from = sound->rpm;
	const float heard_to = heard_from + ((scene->car ? 1.0f : 0.0f) - heard_from) * eases(0.12f);
	if (scene->car) {
		if (!sound->told) {
			// A car that has just been got into: nothing glides there from the last one's.
			sound->rpm = clamp(scene->rpm, 200.0f, MOTOR_MOST_RPM);
			sound->speed = fabsf(scene->speed_ms);
			sound->thumps = scene->thumps;
			sound->starts = scene->starts - 1;
		}
		sound->rpm += (clamp(scene->rpm, 200.0f, MOTOR_MOST_RPM) - sound->rpm) * eases(0.035f);
		sound->throttle += (clamp(scene->throttle, 0.0f, 1.0f) - sound->throttle) * eases(0.03f);
		sound->load += (clamp(scene->load, -1.0f, 1.0f) - sound->load) * eases(0.05f);
		sound->speed += (fabsf(scene->speed_ms) - sound->speed) * eases(0.08f);
		sound->squeal += (clamp(scene->squeal, 0.0f, 1.0f) - sound->squeal) *
			eases(scene->squeal > sound->squeal ? 0.04f : 0.16f);
		sound->scrape += (clamp(scene->scrape, 0.0f, 1.0f) - sound->scrape) * eases(0.06f);
		sound->far += (clamp(scene->far, 0.0f, 1.0f) - sound->far) * eases(0.25f);
		if (scene->thumps != sound->thumps) {
			sound->thumps = scene->thumps;
			const float hard = clamp(scene->thump, 0.05f, 1.0f);
			if (sound->thump_clip)
				play(sound, sound->thump_clip, 0.3f + 0.7f * hard);
			sound->thump_left = 0.24f;
			sound->thump_phase = 0.0f;
			sound->thump_hard = sound->thump_clip ? 0.35f * hard : hard;
		}
		if (scene->starts != sound->starts) {
			sound->starts = scene->starts;
			if (sound->start)
				play(sound, sound->start, 0.8f);
		}
	} else {
		sound->squeal *= 1.0f - eases(0.1f);
		sound->scrape *= 1.0f - eases(0.1f);
	}
	sound->told = scene->car;
	if (heard_from < 1e-4f && heard_to < 1e-4f) {
		sound->heard = 0.0f;
		sound->made += SOUND_FRAME_SAMPLES;
		return;
	}
	const float rpm_to = sound->rpm;
	const float speed = sound->speed;
	const float near = 1.0f - 0.45f * sound->far;

	// The engine, in one channel, then to the two in front and a little behind.
	static float engine[SOUND_FRAME_SAMPLES];
	memset(engine, 0, sizeof engine);
	const float pull = clamp((sound->load + 0.15f) / 0.75f, 0.0f, 1.0f);
	const float on_share = sound->off_count ? pull * pull * (3.0f - 2.0f * pull) : 1.0f;
	const float level = (0.42f + 0.58f * powf(sound->throttle, 0.8f)) * (0.78f + 0.22f * rpm_to / 6000.0f);
	if (sound->on_count) {
		float gains[ENGINE_LOOPS_MAX];
		loop_gains(sound->on, sound->on_count, rpm_to, gains);
		loops_mix(sound->on, sound->on_count, gains, sqrtf(on_share) * level, rpm_from, rpm_to, engine);
		loop_gains(sound->off, sound->off_count, rpm_to, gains);
		loops_mix(sound->off, sound->off_count, gains, sqrtf(1.0f - on_share) * (0.5f + 0.2f * level), rpm_from,
			rpm_to, engine);
	} else {
		engine_sums(sound, rpm_from, rpm_to, sound->throttle, sound->load, engine);
	}
	// From far off, and with the throttle shut where there are no recordings of that, its high part is less.
	const float shut = sound->off_count || !sound->on_count ? 0.0f : 1.0f - on_share;
	filter_set(&sound->engine_far, 11000.0f - 7500.0f * sound->far - 5500.0f * shut * (1.0f - sound->far), 0.7f);
	for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES; s++) {
		const float value = filter_low(&sound->engine_far, engine[s], NULL) * near * 0.9f;
		out[0][s] += value;
		out[1][s] += value;
		out[4][s] += value * 0.22f;
		out[5][s] += value * 0.22f;
	}

	// The road under the tyres and the wind, each side its own noise with something of the other's.
	const float fast = clamp(speed / 38.0f, 0.0f, 1.3f);
	const float road_gain = 0.2f * fast * sqrtf(fast) * near;
	const float wind_gain = 0.6f * fast * fast * sqrtf(fast) * near;
	sound->gust += (noise(sound) - sound->gust) * 0.02f;
	if (road_gain > 1e-4f || wind_gain > 1e-4f) {
		for (uint32_t side = 0; side < SIDES; side++) {
			filter_set(&sound->road[side], 170.0f + 27.0f * speed, 0.75f);
			filter_set(&sound->tread[side], 210.0f + 31.0f * speed, 3.0f);
			filter_set(&sound->wind[side], 420.0f + 30.0f * speed * (1.0f + 0.5f * sound->gust), 0.9f);
		}
		for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES; s++) {
			float road[SIDES];
			float wind[SIDES];
			for (uint32_t side = 0; side < SIDES; side++) {
				const float white = noise(sound);
				float band = 0.0f;
				road[side] = filter_low(&sound->road[side], pink(&sound->road_pink[side], white) * 3.0f, NULL);
				(void)filter_low(&sound->tread[side], white, &band);
				road[side] += band * 0.07f;
				(void)filter_low(&sound->wind[side], noise(sound), &band);
				wind[side] = band * (1.0f + 1.6f * sound->gust);
			}
			for (uint32_t side = 0; side < SIDES; side++) {
				const float both = (road[side] * 0.8f + road[1 - side] * 0.35f) * road_gain +
					(wind[side] * 0.85f + wind[1 - side] * 0.3f) * wind_gain;
				out[fronts[side]][s] += both;
				out[backs[side]][s] += both * 0.45f;
			}
		}
	}

	// A tyre that slides: a recording of one where there is one, else two notes that waver, each rung by a
	// filter at its own height, with the hiss of the rubber.
	if (sound->squeal > 1e-3f) {
		const float gain = sound->squeal * near * 0.45f;
		if (sound->skid) {
			const double rate = (double)sound->skid->rate_hz / SOUND_RATE_HZ * (0.92 + 0.12 * (double)fast);
			for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES; s++) {
				const float value = clip_at(sound->skid, sound->skid_at, true) * gain * 1.6f;
				out[0][s] += value;
				out[1][s] += value;
				sound->skid_at += rate;
				if (sound->skid_at >= (double)sound->skid->count)
					sound->skid_at -= (double)(sound->skid->count - sound->skid->loop_from);
			}
		} else {
			static const float notes[2] = { 930.0f, 1340.0f };
			for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES; s++) {
				float sum = 0.0f;
				for (uint32_t n = 0; n < 2; n++) {
					sound->squeal_drift[n] += (noise(sound) - sound->squeal_drift[n]) * 0.0012f;
					const float hz = notes[n] * (1.0f + 1.8f * sound->squeal_drift[n]) * (0.9f + 0.1f * fast);
					sound->squeal_phase[n] += hz / SOUND_RATE_HZ;
					if (sound->squeal_phase[n] >= 1.0f)
						sound->squeal_phase[n] -= 1.0f;
					if ((s & 31u) == 0)
						filter_set(&sound->squeal_ring[n], hz, 9.0f);
					float band = 0.0f;
					const float saw = 2.0f * sound->squeal_phase[n] - 1.0f;
					(void)filter_low(&sound->squeal_ring[n], saw * 0.5f + noise(sound) * 0.9f, &band);
					sum += band * (n == 0 ? 0.6f : 0.4f);
				}
				out[0][s] += sum * gain;
				out[1][s] += sum * gain;
			}
		}
	}

	// A wall scraped along: a harsh noise that comes and goes as the metal catches.
	if (sound->scrape > 1e-3f) {
		filter_set(&sound->scrape_ring, 2100.0f + 900.0f * fast, 1.3f);
		for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES; s++) {
			sound->scrape_rough += (fabsf(noise(sound)) - sound->scrape_rough) * 0.006f;
			float band = 0.0f;
			const float low = filter_low(&sound->scrape_ring, noise(sound), &band);
			const float value = (band * 0.8f + low * 0.5f) * sound->scrape_rough * 3.4f * sound->scrape * near * 0.5f;
			out[0][s] += value;
			out[1][s] += value;
		}
	}

	// A thump: a low note that falls and dies in a fifth of a second, and a crunch of noise over it.
	if (sound->thump_left > 0.0f) {
		filter_set(&sound->thump_crunch, 850.0f, 0.8f);
		for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES && sound->thump_left > 0.0f; s++) {
			const float gone = 0.24f - sound->thump_left;
			sound->thump_phase += (88.0f - 190.0f * gone) / SOUND_RATE_HZ;
			const float body = sinf(TWO_PI * sound->thump_phase) * expf(-gone / 0.06f);
			const float crunch = filter_low(&sound->thump_crunch, noise(sound), NULL) * expf(-gone / 0.035f);
			const float value = (body * 0.9f + crunch * 0.8f) * sound->thump_hard * 0.8f;
			out[0][s] += value;
			out[1][s] += value;
			out[3][s] += body * sound->thump_hard * 0.5f;
			sound->thump_left -= 1.0f / SOUND_RATE_HZ;
		}
	}

	// What is played once.
	for (uint32_t i = 0; i < SHOTS_MAX; i++) {
		Shot *const shot = &sound->shots[i];
		if (!shot->clip)
			continue;
		const double rate = (double)shot->clip->rate_hz / SOUND_RATE_HZ;
		for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES; s++) {
			if (shot->at >= (double)(shot->clip->count - 1)) {
				shot->clip = NULL;
				break;
			}
			const float value = clip_at(shot->clip, shot->at, false) * shot->gain * near;
			out[0][s] += value;
			out[1][s] += value;
			shot->at += rate;
		}
	}

	// The traffic that passes: the hiss of each one's tyres and the hum of its engine, from where it is.
	passers_set(sound, scene);
	const float ease = eases(0.09f);
	for (uint32_t v = 0; v < SOUND_PASSERS_MAX; v++) {
		Passer *const voice = &sound->passers[v];
		float to[4];
		float loud = 0.0f;
		for (uint32_t c = 0; c < 4; c++) {
			to[c] = voice->gain[c] + (voice->wanted[c] - voice->gain[c]) * ease;
			loud += to[c] + voice->gain[c];
		}
		if (loud < 1e-4f) {
			memset(voice->gain, 0, sizeof voice->gain);
			continue;
		}
		static const uint32_t where[4] = { 0, 1, 4, 5 };
		for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES; s++) {
			voice->hum_phase += voice->hum_hz / SOUND_RATE_HZ;
			if (voice->hum_phase >= 1.0f)
				voice->hum_phase -= 1.0f;
			// The hum: a curve like a sine and one an octave over it, which cost no sine each: four voices of
			// three sines a sample would be three thousand sines a frame.
			const float once = 2.0f * voice->hum_phase - 1.0f;
			float twice = 4.0f * voice->hum_phase + 0.2f;
			twice = 2.0f * (twice - floorf(twice)) - 1.0f;
			const float hum = (4.0f * once * (1.0f - fabsf(once)) + 2.0f * twice * (1.0f - fabsf(twice))) * voice->hum;
			const float tyres = filter_low(&voice->tyres, pink(&voice->pink, noise(sound)) * 3.0f, NULL);
			voice->low += (hum - voice->low) * 0.08f;
			const float value = tyres + voice->low;
			const float share = (float)s / SOUND_FRAME_SAMPLES;
			for (uint32_t c = 0; c < 4; c++)
				out[where[c]][s] += value * (voice->gain[c] + (to[c] - voice->gain[c]) * share);
		}
		memcpy(voice->gain, to, sizeof voice->gain);
	}

	// All of it as loud as a car is heard at all, with what doesn't change taken out, and held to what the
	// driver takes: nothing is cut flat, a sum too loud is bent over.
	for (uint32_t c = 0; c < SOUND_CHANNELS; c++) {
		if (c == 2)
			continue;
		float *const channel = out[c];
		for (uint32_t s = 0; s < SOUND_FRAME_SAMPLES; s++) {
			const float heard = heard_from + (heard_to - heard_from) * (float)s / SOUND_FRAME_SAMPLES;
			const float in = channel[s] * heard;
			const float steady = in - sound->steady_in[c] + 0.9985f * sound->steady_out[c];
			sound->steady_in[c] = in;
			sound->steady_out[c] = steady;
			const float loud = fabsf(steady);
			if (loud > sound->peak)
				sound->peak = loud;
			const float bent = clamp(steady, -3.0f, 3.0f);
			channel[s] = bent * (27.0f + bent * bent) / (27.0f + 9.0f * bent * bent);
		}
	}
	sound->heard = heard_to;
	sound->made += SOUND_FRAME_SAMPLES;
}
