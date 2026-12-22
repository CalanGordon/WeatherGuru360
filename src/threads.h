// Where the app's threads run. xsdk starts every thread on its creator's hardware thread (xsdk:docs/GUIDE.md, "Threads
// and where they run"), so each of the app's moves itself: the console has three cores of two hardware threads each,
// and the drawing thread keeps its core to itself.

#ifndef APP_THREADS_H
#define APP_THREADS_H

#include <stdint.h>

// The hardware threads off the drawing thread's core, by the number threads_move takes.
enum { THREADS_OTHER = 4 };

// Takes the calling thread's hardware thread as the drawing thread's. Once, from main.
void threads_init(void);
// Moves the calling thread to one of the hardware threads off the drawing thread's core: 0 and 1 are one core's two,
// 2 and 3 the other's, and higher numbers go round again. A failure is logged under `name`.
void threads_move(uint32_t index, const char *name);

#endif
