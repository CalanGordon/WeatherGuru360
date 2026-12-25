#include "motor.h"

#include <math.h>

// Turns a minute of the engine for a metre a second of the car, in each gear: first runs out at 15 m/s, the
// fifth would at 72, were the car that fast.
static const float RPM_FOR_MS[MOTOR_GEARS + 1] = { 0.0f, 433.0f, 241.0f, 162.0f, 118.0f, 90.0f };
static const float RPM_FOR_MS_BACK = 470.0f;
// With a light foot the gearbox changes up early, and with the pedal down it holds a gear to near the most.
static const float UP_LIGHT_RPM = 2300.0f;
static const float UP_FULL_RPM = 6250.0f;
static const float DOWN_LIGHT_RPM = 1250.0f;
static const float DOWN_FULL_RPM = 3300.0f;
// A change takes this long, with the throttle shut, and none follows for a while.
static const float CHANGE_S = 0.24f;
static const float BETWEEN_S = 0.7f;
// How fast a foot moves the throttle, shares a second, and how fast an engine free of the wheels gains and
// loses turns, a minute a second.
static const float FOOT_DOWN = 9.0f;
static const float FOOT_UP = 13.0f;
static const float GAINS = 7000.0f;
static const float LOSES = 4200.0f;
static const float LOSES_CHANGING = 11000.0f;
static const float LOAD_RATE = 11.0f;

static float clamp(float value, float low, float high)
{
	return fminf(fmaxf(value, low), high);
}

static float toward(float value, float wanted, float most)
{
	return value + clamp(wanted - value, -most, most);
}

void motor_start(Motor *motor)
{
	*motor = (Motor){ .running = true, .rpm = MOTOR_IDLE_RPM, .gear = 1, .since = BETWEEN_S };
}

float motor_wheels_rpm(int32_t gear, float speed_ms)
{
	if (gear < 0)
		return fabsf(speed_ms) * RPM_FOR_MS_BACK;
	return fabsf(speed_ms) * RPM_FOR_MS[gear < 1 ? 1 : gear > MOTOR_GEARS ? MOTOR_GEARS : gear];
}

void motor_step(Motor *motor, float seconds, float speed_ms, float pedal, bool braking)
{
	if (!motor->running || seconds <= 0.0f)
		return;
	seconds = fminf(seconds, 0.1f);
	pedal = clamp(pedal, -1.0f, 1.0f);
	const bool backwards = speed_ms < -0.3f || (pedal < 0.0f && speed_ms <= 0.5f && !braking);
	float foot = 0.0f;
	if (!braking)
		foot = backwards ? fmaxf(-pedal, 0.0f) : fmaxf(pedal, 0.0f);

	motor->since += seconds;
	if (backwards) {
		motor->gear = -1;
		motor->changing = 0.0f;
	} else if (motor->gear < 1) {
		motor->gear = 1;
	}
	if (motor->changing > 0.0f) {
		motor->changing = fmaxf(motor->changing - seconds, 0.0f);
	} else if (motor->gear >= 1 && motor->since >= BETWEEN_S) {
		const float turns = motor_wheels_rpm(motor->gear, speed_ms);
		const float up_at = UP_LIGHT_RPM + (UP_FULL_RPM - UP_LIGHT_RPM) * powf(foot, 1.5f);
		const float down_at = DOWN_LIGHT_RPM + (DOWN_FULL_RPM - DOWN_LIGHT_RPM) * foot;
		int32_t gear = motor->gear;
		if (gear < MOTOR_GEARS && turns > up_at)
			gear++;
		else if (gear > 1 && turns < down_at && motor_wheels_rpm(gear - 1, speed_ms) < UP_FULL_RPM - 400.0f)
			gear--;
		if (gear != motor->gear) {
			motor->gear = gear;
			motor->changing = CHANGE_S;
			motor->since = 0.0f;
			motor->changes++;
		}
	}

	const float open = motor->changing > 0.0f ? 0.0f : foot;
	motor->throttle = toward(motor->throttle, open, (open > motor->throttle ? FOOT_DOWN : FOOT_UP) * seconds);
	// What is between the engine and the wheels slips while the wheels are slow: the engine is never under
	// its rest, and with the pedal down in a car that hardly moves it comes up to where it pulls.
	const float slips = MOTOR_IDLE_RPM + (MOTOR_STALL_RPM - MOTOR_IDLE_RPM) * motor->throttle;
	const float wanted = fminf(fmaxf(motor_wheels_rpm(motor->gear, speed_ms), slips), MOTOR_MOST_RPM);
	const float loses = motor->changing > 0.0f ? LOSES_CHANGING : LOSES;
	motor->rpm = clamp(toward(motor->rpm, wanted, (wanted > motor->rpm ? GAINS : loses) * seconds),
		MOTOR_IDLE_RPM * 0.9f, MOTOR_MOST_RPM);

	float load = motor->throttle;
	if (motor->throttle < 0.03f && motor->rpm > MOTOR_IDLE_RPM + 350.0f)
		load = -fminf((motor->rpm - MOTOR_IDLE_RPM - 350.0f) / 2600.0f, 1.0f);
	motor->load = toward(motor->load, load, LOAD_RATE * seconds);

	motor->wobble += seconds * 5.1f;
	if (motor->wobble > 6.2831853f)
		motor->wobble -= 6.2831853f;
}
