#include "threads.h"

#include "app_log.h"
#include "xsdk/thread.h"

static uint32_t drawing_thread;

void threads_init(void)
{
	drawing_thread = xsdk_thread_hardware_thread();
	app_log("threads: drawing on hardware thread %u of %u", (unsigned)drawing_thread, (unsigned)XSDK_HARDWARE_THREADS);
}

void threads_move(uint32_t index, const char *name)
{
	// A core's two hardware threads are 2n and 2n + 1.
	const uint32_t cores = XSDK_HARDWARE_THREADS / 2;
	const uint32_t core = (drawing_thread / 2 + 1 + index % THREADS_OTHER / 2) % cores;
	const uint32_t hardware_thread = core * 2 + index % 2;
	const NTSTATUS status = xsdk_thread_move(hardware_thread);
	if (!NT_SUCCESS(status))
		app_log("threads: xsdk_thread_move to %u failed for %s: 0x%08X", (unsigned)hardware_thread, name,
			(unsigned)status);
}
