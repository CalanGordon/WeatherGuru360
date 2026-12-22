// What the globe takes from the network, fetched on a thread of its own so the frames never wait for it: the true
// time, and the clouds as the weather satellites see them now.

#ifndef APP_NET_H
#define APP_NET_H

#include <stdbool.h>
#include <stddef.h>

#include "clouds.h"

// Starts the network thread. Once, after http_start.
void net_start(void);
// After http_stop: waits a few seconds for the thread to end. False if it is still inside a name lookup, and so left
// to the title's exit: libcurl must then be left as it is too.
bool net_stop(void);
// The clouds that have arrived since the last call: the satellites' map of the whole Earth, brighter the colder and
// so the higher the cloud top, and 0 where no satellite sees, wrapped onto a cube. The caller frees it.
bool net_take_clouds(CloudsCube *clouds);
// Seconds to add to the console's clock for the true time, from the network's own; 0 until it has been heard, and
// where the two agree to within a minute.
double net_clock_correction(void);
// Whether the time has been asked for and the answer, or none, has come: until then the console's clock is all
// there is to go by.
bool net_clock_settled(void);
// A line for the screen on how the network stands.
void net_status(char *text, size_t size_bytes);

#endif
