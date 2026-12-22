// Where the sun is over the Earth at a moment, so the globe's day and night fall where they really do.

#ifndef APP_SUN_H
#define APP_SUN_H

#include <time.h>

#include "vecmath.h"

// The point of the ground the sun is straight above at a UTC time, in radians.
void sun_subsolar_point(time_t utc, float *lat, float *lon);
// The unit vector from the Earth's centre to the sun at a UTC time, in the globe's axes (vecmath.h).
Vec3 sun_direction(time_t utc);

#endif
