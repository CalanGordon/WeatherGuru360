// Hello from xSDK: the start of an app made from x360-app-template. It shows three lines of text on a 1280x720 screen,
// the console's IP address among them, and goes back to the dashboard on B or Back, or through the Guide's Xbox Home.
//
// Based on xsdk's samples/template (MIT licence, copyright (c) 2026 Mena; LICENSES/xsdk-MIT.txt). The calls are in
// xsdk's docs/GUIDE.md by task, and what breaks a title on the console and not on a PC in its docs/PITFALLS.md.

#include <arpa/inet.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/net.h"
#include "xsdk/present.h"
#include "xsdk/splash.h"
#include "xsdk/text.h"
#include "xsdk/texture.h"
#include "xsdk/xam.h"

enum {
	SPLASH_MS = 2000,
	BUFFERS = 2,
	SWAP_INTERVAL = 1,
	// The Guide's first opening held a frame up 2.7 s (xsdk:docs/HARDWARE.md, "The Guide, milestone 37").
	BEGIN_TIMEOUT_MS = 5000,
	FENCE_TIMEOUT_MS = 1000,
	MAX_WIDTH = 1280,
	CONTROLLERS = 4,
	EXIT_BUTTONS = INPUT_GAMEPAD_B | INPUT_GAMEPAD_BACK,
	// XAM takes a while to get an address: ask twice a second, for up to 20 s.
	ADDRESS_EVERY_FRAMES = 30,
	ADDRESS_LAST_FRAME = 1200,
	TEXT_LINE_MAX = 64,
};

// Colours stay out of the enum: one past INT_MAX would make every constant in it unsigned (xsdk:docs/PITFALLS.md,
// "Colours in an enum").
static const uint32_t BACKGROUND_ARGB = 0xFF102040;
static const uint32_t TITLE_ARGB = 0xFFFFFFFF;
static const uint32_t DIM_ARGB = 0xFFA0B4C8;

static const char TITLE[] = "Hello from xSDK";
static const char HINT[] = "Press B or Back to exit";

// Where the three lines go, worked out from the size xsdk_present_open gave: 1280x720, or the kernel's 640x480 on an
// interlaced output.
typedef struct {
	uint32_t width;
	uint32_t height;
	uint32_t title_scale;
	uint32_t line_scale;
	int32_t title_y;
	int32_t address_y;
	int32_t hint_y;
} Layout;

static char address_line[TEXT_LINE_MAX] = "Console IP: looking...";

static void check_first_frame(uint32_t address, const Layout *layout);
static void log_checks(void);

static Layout layout_for(uint32_t width, uint32_t height)
{
	Layout layout = { .width = width, .height = height };
	layout.title_scale = width >= MAX_WIDTH ? 4 : 2;
	layout.line_scale = layout.title_scale / 2;
	const int32_t title_height = (int32_t)(XSDK_TEXT_CELL_HEIGHT * layout.title_scale);
	const int32_t line_height = (int32_t)(XSDK_TEXT_CELL_HEIGHT * layout.line_scale);
	layout.title_y = (int32_t)(height / 2) - title_height * 3 / 2;
	layout.address_y = layout.title_y + title_height + line_height / 2;
	layout.hint_y = layout.address_y + line_height * 2;
	return layout;
}

// One line, centred across the frame, its cells' top at y.
static void draw_centred(const Layout *layout, int32_t y, uint32_t scale, uint32_t argb, const char *text)
{
	uint32_t text_width = 0;
	uint32_t text_height = 0;
	xsdk_text_measure(text, scale, &text_width, &text_height);
	const int32_t x = text_width < layout->width ? (int32_t)((layout->width - text_width) / 2) : 0;
	xsdk_text_draw(x, y, scale, argb, text);
}

// The console's address into address_line, once XAM has one. The first call starts the network.
static void update_address(uint32_t frame)
{
	static bool settled;
	if (settled || frame % ADDRESS_EVERY_FRAMES != 0)
		return;
	struct in_addr address = { 0 };
	const int error = xsdk_net_address(&address);
	if (error == EAGAIN && frame < ADDRESS_LAST_FRAME)
		return;
	settled = true;
	char text[INET_ADDRSTRLEN] = "";
	if (error == 0 && inet_ntop(AF_INET, &address, text, sizeof text)) {
		(void)snprintf(address_line, sizeof address_line, "Console IP: %s", text);
		xsdk_log_write("app: the console's address is %s", text);
	} else {
		(void)snprintf(address_line, sizeof address_line, "Console IP: not connected");
		xsdk_log_write("app: xsdk_net_address failed: %d", error);
	}
}

// The buttons down on any of the four controllers; 0 with none connected.
static uint16_t buttons_down(void)
{
	uint16_t down = 0;
	for (uint32_t i = 0; i < CONTROLLERS; i++) {
		INPUT_STATE state = { 0 };
		if (XamInputGetState(i, 0, &state) == ERROR_SUCCESS)
			down |= state.gamepad.buttons;
	}
	return down;
}

// Whether B or Back was pressed to end the app. A button counts only once it has been seen up with the Guide closed,
// so the B that closes the Guide, or one held as the app starts, doesn't end it: a title that ends while the Guide is
// open hangs (xsdk:docs/PITFALLS.md, "Ending under the Guide").
static bool exit_pressed(void)
{
	static bool armed;
	const bool guide_open = xsdk_system_ui_open();
	const bool down = buttons_down() & EXIT_BUTTONS;
	if (guide_open || !down) {
		armed = !guide_open;
		return false;
	}
	return armed;
}

// Each frame: read the controllers, draw the text into eDRAM, then resolve eDRAM into the next front buffer and show
// it. A resolve undoes the target and the text's state, so both are set again every frame.
static void run(const Layout *layout)
{
	for (uint32_t frame = 0;; frame++) {
		if (exit_pressed()) {
			xsdk_log_write("app: B or Back pressed");
			return;
		}
		update_address(frame);
		uint32_t address;
		const NTSTATUS status = xsdk_present_begin(&address, BEGIN_TIMEOUT_MS);
		if (!NT_SUCCESS(status)) {
			xsdk_log_write("app: xsdk_present_begin failed: 0x%08X", (unsigned)status);
			return;
		}
		xsdk_gpu_set_target(layout->width, layout->height);
		draw_centred(layout, layout->title_y, layout->title_scale, TITLE_ARGB, TITLE);
		draw_centred(layout, layout->address_y, layout->line_scale, TITLE_ARGB, address_line);
		draw_centred(layout, layout->hint_y, layout->line_scale, DIM_ARGB, HINT);
		// The resolve copies eDRAM into the front buffer, then clears eDRAM for the next frame.
		xsdk_gpu_resolve(address, layout->width, layout->height, BACKGROUND_ARGB);
		// Frame 0's text lands on whatever eDRAM held; frame 1's, on the first clear.
		if (frame == 1)
			check_first_frame(address, layout);
		xsdk_present_end();
	}
}

int main(void)
{
	xsdk_log_write("app: %s; press B or Back to end", TITLE);
	const NTSTATUS splash = xsdk_splash_show(SPLASH_MS);
	if (!NT_SUCCESS(splash))
		xsdk_log_write("app: xsdk_splash_show failed: 0x%08X", (unsigned)splash);
	NTSTATUS status = xsdk_gpu_open();
	if (!NT_SUCCESS(status)) {
		xsdk_log_write("app: xsdk_gpu_open failed: 0x%08X", (unsigned)status);
		return 1;
	}
	// From here the title's exit gives back whatever is still open.
	status = xsdk_text_open();
	if (!NT_SUCCESS(status)) {
		xsdk_log_write("app: xsdk_text_open failed: 0x%08X", (unsigned)status);
		return 1;
	}
	uint32_t width = 0;
	uint32_t height = 0;
	status = xsdk_present_open(XSDK_DISPLAY_720P, BUFFERS, SWAP_INTERVAL, &width, &height);
	if (!NT_SUCCESS(status)) {
		xsdk_log_write("app: xsdk_present_open failed: 0x%08X", (unsigned)status);
		return 1;
	}
	xsdk_log_write("app: the display is %ux%u", (unsigned)width, (unsigned)height);
	const Layout layout = layout_for(width, height);
	run(&layout);
	xsdk_present_close();
	xsdk_text_close();
	status = xsdk_gpu_close();
	if (!NT_SUCCESS(status))
		xsdk_log_write("app: xsdk_gpu_close failed: 0x%08X", (unsigned)status);
	xsdk_log_write("app: done");
	log_checks();
	return 0;
}

// The checks: what the app can tell of itself from the log, as nobody building it can see the screen.

static uint32_t passed_count;
static uint32_t failed_count;

static void check(const char *name, bool passed)
{
	xsdk_log_write("%s: %s", passed ? "PASS" : "FAIL", name);
	passed_count += passed;
	failed_count += !passed;
}

static void log_checks(void)
{
	xsdk_log_write("checks: %u passed, %u failed", (unsigned)passed_count, (unsigned)failed_count);
}

// Row y of a frame the GPU has resolved into row, each pixel as 0xAARRGGBB. The frame lies in memory as a tiled texture
// does, so a download untiles it, and holds each pixel's bytes B, G, R, then A (xsdk:docs/HARDWARE.md, "A title's
// buffer on screen").
static bool frame_row(uint32_t address, const Layout *layout, uint32_t y, uint32_t row[MAX_WIDTH])
{
	XsdkTexture frame;
	if (layout->width > MAX_WIDTH || y >= layout->height ||
		!NT_SUCCESS(xsdk_texture_init(&frame, XSDK_FORMAT_A8R8G8B8, layout->width, layout->height, 1, true)))
		return false;
	xsdk_texture_attach(&frame, xsdk_present_pixels(address));
	xsdk_texture_download_rows(&frame, 0, y, 1, row, MAX_WIDTH * sizeof row[0]);
	for (uint32_t x = 0; x < layout->width; x++)
		row[x] = __builtin_bswap32(row[x]);
	return true;
}

// Once the GPU has finished the frame: the row above the title holds the background alone, and a row through the
// middle of the title holds the title's colour on the background.
static void check_first_frame(uint32_t address, const Layout *layout)
{
	const NTSTATUS status = xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
	if (!NT_SUCCESS(status))
		xsdk_log_write("app: xsdk_gpu_wait failed: 0x%08X", (unsigned)status);
	static uint32_t row[MAX_WIDTH];

	const uint32_t empty_y = (uint32_t)layout->title_y / 2;
	uint32_t background = 0;
	bool got = NT_SUCCESS(status) && frame_row(address, layout, empty_y, row);
	for (uint32_t x = 0; got && x < layout->width; x++)
		background += row[x] == BACKGROUND_ARGB;
	if (got && background != layout->width)
		xsdk_log_write("app: row %u held the background in %u of %u pixels, its first %08X", (unsigned)empty_y,
			(unsigned)background, (unsigned)layout->width, (unsigned)row[0]);
	check("app: the first resolved frame holds the background above the title", got && background == layout->width);

	const uint32_t title_y = (uint32_t)layout->title_y + XSDK_TEXT_CELL_HEIGHT * layout->title_scale / 2;
	uint32_t title = 0;
	background = 0;
	got = NT_SUCCESS(status) && frame_row(address, layout, title_y, row);
	for (uint32_t x = 0; got && x < layout->width; x++) {
		// The colour alone: what blending leaves in a pixel's alpha isn't the text's to say.
		title += (row[x] & 0x00FFFFFF) == (TITLE_ARGB & 0x00FFFFFF);
		background += row[x] == BACKGROUND_ARGB;
	}
	xsdk_log_write("app: row %u held the title's colour in %u pixels and the background in %u", (unsigned)title_y,
		(unsigned)title, (unsigned)background);
	check("app: the first resolved frame holds the title on the background", got && title > 0 && background > 0);
}
