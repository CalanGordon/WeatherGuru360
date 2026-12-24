// The aircraft in the air now, asked of the network on a thread of its own: the whole world's from the OpenSky
// Network every few minutes, and those about the place looked at from adsb.lol, or adsb.fi if that fails, every
// few seconds while the camera is near enough to tell them apart. Nothing of it is kept on disk.
#ifndef APP_AIRCRAFT_LOADER_H
#define APP_AIRCRAFT_LOADER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aircraft.h"

typedef struct {
	// Answers read of the whole world and of the place looked at, and requests for each that failed.
	uint32_t world;
	uint32_t world_failed;
	uint32_t near;
	uint32_t near_failed;
	// The aircraft the last answer of each gave, and those held now, on the ground and in the air.
	uint32_t world_last;
	uint32_t near_last;
	uint32_t held;
	uint32_t flying;
	// How many bytes the last answer of the world was, and how long it took, the request and the reading.
	uint32_t world_bytes;
	float world_seconds;
	float world_read_seconds;
	// When the world was last heard, seconds since 1970, or 0.
	double world_at;
} AircraftLoaderCounts;

// Starts the thread. Once, after http_start.
void aircraft_loader_start(void);
// After http_stop: waits a few seconds for the thread to end. False if it is still busy.
bool aircraft_loader_stop(void);
// What the view is of: whether aircraft are wanted at all, the place looked at and from how high, in Earth
// radii, and which of the app's two spheres is drawn (earth.h).
void aircraft_loader_look(bool wanted, double lat, double lon, float height, bool squashed);
// The newest list, if it is another than `*number` names.
bool aircraft_loader_take(AircraftShown *shown, uint32_t *number);
void aircraft_loader_counts(AircraftLoaderCounts *counts);
// The true time as the loader has it, seconds since 1970.
double aircraft_loader_now(void);

#endif
