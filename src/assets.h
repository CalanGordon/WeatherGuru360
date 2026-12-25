// The files built into the .xex, so the globe has its maps before anything arrives over the network (assets/README.md
// says where each came from).

#ifndef APP_ASSETS_H
#define APP_ASSETS_H

#include <stddef.h>

typedef struct {
	const unsigned char *bytes;
	size_t size_bytes;
} Asset;

// The Earth by day and by night, each a JPEG of the whole planet, longitude 180 west at the left edge and the north
// pole at the top.
extern const Asset asset_earth_day;
extern const Asset asset_earth_night;
// The land's heights over the whole Earth, the tile of zoom 0 that src/terrain.h describes.
extern const Asset asset_land;
// The certificate authorities HTTPS trusts: Mozilla's roots as mbedtls-xenon carries them, in PEM, with a 0 after them.
extern const Asset asset_ca_roots;
// The borders and the names, as the build makes them of Natural Earth's files (src/atlas.h, tools/atlas.c).
extern const Asset asset_atlas;
// The car, as the build makes it of Khronos's sample model (src/car.h, tools/car.c).
extern const Asset asset_car;
// The traffic's vehicles, as the build makes them of the Open Source Robotics Foundation's models
// (src/fleet.h, tools/fleet.c).
extern const Asset asset_fleet;
// The aircraft, as the build makes them of their makers' models (src/hangar.h, tools/hangar.c).
extern const Asset asset_hangar;
// The car's sounds, as the build makes them of recordings (src/sound.h, tools/sounds.c).
extern const Asset asset_sounds;

// Two seconds of a camera's video, 33 pictures of 480 by 270: the init file and a segment of the Iowa
// Department of Transportation's stream of one of its cameras (tests/video/README.md), by which the app
// checks its decoder when it starts (src/cams_loader.c).
extern const Asset asset_video_init;
extern const Asset asset_video_segment;

#endif
