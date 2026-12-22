#include "sun.h"

// NOAA's low-accuracy solar position, from its "General Solar Position Calculations" (the Global Monitoring
// Laboratory's solar calculator): the declination and the equation of time as Fourier series in the fractional year.
// It is good to a fraction of a degree, a few pixels of the terminator at most.
void sun_subsolar_point(time_t utc, float *lat, float *lon)
{
	struct tm tm;
	gmtime_r(&utc, &tm);
	const double hours = tm.tm_hour + tm.tm_min / 60.0 + tm.tm_sec / 3600.0;
	const double year = 2.0 * 3.14159265358979323846 / 365.0 * (tm.tm_yday + (hours - 12.0) / 24.0);
	const double equation_minutes = 229.18 * (0.000075 + 0.001868 * cos(year) - 0.032077 * sin(year) -
		0.014615 * cos(2.0 * year) - 0.040849 * sin(2.0 * year));
	const double declination = 0.006918 - 0.399912 * cos(year) + 0.070257 * sin(year) - 0.006758 * cos(2.0 * year) +
		0.000907 * sin(2.0 * year) - 0.002697 * cos(3.0 * year) + 0.00148 * sin(3.0 * year);
	// The sun is over the meridian whose true solar time is noon; the Earth turns 15 degrees an hour.
	double degrees = 15.0 * (12.0 - hours - equation_minutes / 60.0);
	while (degrees > 180.0)
		degrees -= 360.0;
	while (degrees < -180.0)
		degrees += 360.0;
	*lat = (float)declination;
	*lon = (float)(degrees * 3.14159265358979323846 / 180.0);
}

Vec3 sun_direction(time_t utc)
{
	float lat;
	float lon;
	sun_subsolar_point(utc, &lat, &lon);
	return sphere_point(lat, lon);
}
