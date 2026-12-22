// Screenshots: a frame the GPU has finished, copied out and written beside the .xex as shot_<n>.jpg. mac/shots.sh
// fetches them, so what the console drew can be looked at on the Mac.

#ifndef APP_SHOT_H
#define APP_SHOT_H

#include <stdbool.h>
#include <stdint.h>

// Copies the frame resolved at `address` out and starts writing it as the next shot_<n>.jpg on a thread of its own.
// Call it after the frame's resolve and before xsdk_present_end, on the drawing thread: it waits for the GPU to finish
// the frame. False, with the reason logged, if it can't, or if the shot before is still being written.
bool shot_take(uint32_t address, uint32_t width, uint32_t height, const char *why);
// Waits for a shot still being written.
void shot_finish(void);

#endif
