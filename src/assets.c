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

const Asset asset_earth_day = { earth_day, sizeof earth_day };
const Asset asset_earth_night = { earth_night, sizeof earth_night };
const Asset asset_land = { land, sizeof land };
const Asset asset_ca_roots = { ca_roots, sizeof ca_roots };
const Asset asset_atlas = { atlas, sizeof atlas };
const Asset asset_car = { car, sizeof car };
const Asset asset_fleet = { fleet, sizeof fleet };
