// The car's engine and gearbox, as far as its sound needs them, with no xsdk call in it. The car itself
// (src/car.h) goes by its pedal and has no engine: this says how fast an engine would turn in a car that goes
// so fast with the pedal so far down, through an automatic gearbox of five gears, and how hard it pulls or is
// held back, which is what an engine's sound changes with. None of it moves the car.
#ifndef APP_MOTOR_H
#define APP_MOTOR_H

#include <stdbool.h>
#include <stdint.h>

enum { MOTOR_GEARS = 5 };

// Turns a minute: at rest, the most, and what the gearbox lets the engine come to with the pedal down and the
// car held still.
#define MOTOR_IDLE_RPM 820.0f
#define MOTOR_MOST_RPM 6600.0f
#define MOTOR_STALL_RPM 2500.0f

typedef struct {
	bool running;
	// Turns a minute.
	float rpm;
	// How far the throttle is open, 0 to 1, as a foot moves it and a change of gear shuts it.
	float throttle;
	// How hard the engine pulls, to 1, or is turned by the wheels with the throttle shut, to -1.
	float load;
	// -1 backwards, else 1 to MOTOR_GEARS.
	int32_t gear;
	// Seconds left of a change of gear, and seconds since the last.
	float changing;
	float since;
	// How many changes of gear there have been, up and down.
	uint32_t changes;
	// The engine's own unevenness at rest: where its slow wobble has got to, radians.
	float wobble;
} Motor;

// An engine that has just been started, at rest in first gear.
void motor_start(Motor *motor);
// Takes the engine through `seconds` of a car that goes `speed_ms` metres a second, backwards under 0, with the
// pedal at -1 to 1 as the car has it (src/car.h) and its brake on or not.
void motor_step(Motor *motor, float seconds, float speed_ms, float pedal, bool braking);
// How fast the engine turns with the wheels at a speed in a gear, were nothing between them to slip.
float motor_wheels_rpm(int32_t gear, float speed_ms);

#endif
