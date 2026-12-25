#include "assets.h"

// #embed is C23's, which xsdk's GCC 15 takes in C17 too. The maps are found from this file's folder, and the roots
// and the atlas in the folders the build names with --embed-dir (CMakeLists.txt).

static const unsigned char earth_day[] = {
#embed "../assets/earth_day.jpg"
};
static const unsigned char earth_night[] = {
#embed "../assets/earth_night.jpg"
};
static const unsigned char land[] = {
#embed "../assets/land_0.png"
};
// PEM, ended with a 0 as Mbed TLS reads it, so libcurl needs no copy of its own to add one.
static const unsigned char ca_roots[] = {
#embed <cacert.pem>
	, 0
};

static const unsigned char atlas[] = {
#embed <atlas.bin>
};

static const unsigned char car[] = {
#embed <car.bin>
};

static const unsigned char fleet[] = {
#embed <fleet.bin>
};

static const unsigned char hangar[] = {
#embed <hangar.bin>
};

static const unsigned char sounds[] = {
#embed <sounds.bin>
};

// Two seconds of a traffic camera's stream as its server sent them (tests/video/README.md), which the build's
// own machine decodes too (tests/video_test.c).
static const unsigned char video_init[] = {
#embed "../tests/video/iowa_init.mp4"
};
static const unsigned char video_segment[] = {
#embed "../tests/video/iowa_segment.mp4"
};

const Asset asset_earth_day = { earth_day, sizeof earth_day };
const Asset asset_earth_night = { earth_night, sizeof earth_night };
const Asset asset_land = { land, sizeof land };
const Asset asset_ca_roots = { ca_roots, sizeof ca_roots };
const Asset asset_atlas = { atlas, sizeof atlas };
const Asset asset_car = { car, sizeof car };
const Asset asset_fleet = { fleet, sizeof fleet };
const Asset asset_hangar = { hangar, sizeof hangar };
const Asset asset_sounds = { sounds, sizeof sounds };
const Asset asset_video_init = { video_init, sizeof video_init };
const Asset asset_video_segment = { video_segment, sizeof video_segment };
