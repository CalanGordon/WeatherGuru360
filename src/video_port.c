// What FFmpeg's libraries ask of the C library that xsdk leaves out, for the console alone: GitHub's machine has
// its own, so the video's test is built without this file.
//
// `times`, of which newlib's `clock` is made (xsdk:docs/GUIDE.md, "Doesn't link": a port supplies what it needs
// of that list itself, and drops its own once xsdk has gained the call, or the link finds the name twice).
// libavutil counts on `clock` for a number of chance where it finds no better source of one
// (libavutil/random_seed.c), and its reader of options, which the opening of any decoder links in, has that for
// a colour named "random". Nothing here asks for one. But a `clock` that stood still would keep that code in its
// loop for ever, so this one runs: the time since the console started, given as the processor's time.

#include <stdint.h>
#include <sys/times.h>
#include <time.h>

clock_t times(struct tms *spent)
{
	struct timespec now;
	if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
		return (clock_t)-1;
	const int64_t a_second = (int64_t)CLOCKS_PER_SEC;
	const int64_t ticks = (int64_t)now.tv_sec * a_second + (int64_t)now.tv_nsec * a_second / 1000000000;
	if (spent)
		*spent = (struct tms){ .tms_utime = (clock_t)ticks };
	return (clock_t)ticks;
}
