// Checks of the traffic cameras' video, which need no console: the playlists read, two real segments taken apart
// into their access units, one a fragmented MP4 and one a transport stream, every unit decoded by FFmpeg's H.264
// decoder as the build makes it for GitHub's machine, the pictures made into colours, and what is cut off or isn't
// video at all refused without a byte read past its end. The build workflow compiles and runs this after
// tests/host_test.c and before it builds the app, once as it is, for the times, and once with the compiler's
// checks of every address read (-fsanitize=address,undefined), for the bounds.
//
//   cc -std=gnu17 -isystem <FFmpeg's headers> tests/video_test.c src/app_log.c src/hls.c src/video.c
//     libavcodec.a libavutil.a -lm -pthread
// It reads the samples from tests/video/, so it runs from the repository's root.

#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
#include <malloc.h>
#define HAVE_MALLINFO2 1
#endif

#include <libavcodec/avcodec.h>

#include "../src/app_log.h"
#include "../src/hls.h"
#include "../src/video.h"

enum { UNITS_MAX = 512, TS_PACKET = 188 };

static uint32_t failed;

static void check(const char *name, bool passed)
{
	app_check(name, passed);
	failed += !passed;
}

// A check whose name has a sample's name or a number in it.
__attribute__((format(printf, 2, 3))) static void checkf(bool passed, const char *format, ...)
{
	char name[200];
	va_list arguments;
	va_start(arguments, format);
	(void)vsnprintf(name, sizeof name, format, arguments);
	va_end(arguments);
	check(name, passed);
}

static double now_ms(void)
{
	struct timespec now;
	(void)clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)now.tv_sec * 1000.0 + (double)now.tv_nsec / 1e6;
}

// How many bytes the program has asked for and not given back, where the C library says; 0 where it doesn't.
static size_t in_use(void)
{
#ifdef HAVE_MALLINFO2
	const struct mallinfo2 info = mallinfo2();
	return info.uordblks + info.hblkhd;
#else
	return 0;
#endif
}

// Numbers that look like chance and are the same every run.
static uint32_t chance_state = 0x2545F491u;

static uint32_t chance(void)
{
	chance_state ^= chance_state << 13;
	chance_state ^= chance_state >> 17;
	chance_state ^= chance_state << 5;
	return chance_state;
}

// So many bytes in a block of exactly that size, so that a read past the end is one the compiler's checks see.
static uint8_t *exactly(const uint8_t *bytes, size_t count)
{
	uint8_t *const copy = malloc(count ? count : 1);
	if (!copy) {
		printf("no memory for %zu bytes\n", count);
		exit(2);
	}
	if (count)
		memcpy(copy, bytes, count);
	return copy;
}

typedef struct {
	uint8_t *bytes;
	size_t count;
} File;

// A file, whole; no bytes if it isn't there.
static File read_path(const char *path)
{
	File file = { NULL, 0 };
	FILE *const stream = fopen(path, "rb");
	if (!stream)
		return file;
	if (fseek(stream, 0, SEEK_END) == 0) {
		const long size = ftell(stream);
		if (size > 0 && fseek(stream, 0, SEEK_SET) == 0) {
			file.bytes = malloc((size_t)size);
			if (file.bytes && fread(file.bytes, 1, (size_t)size, stream) == (size_t)size)
				file.count = (size_t)size;
		}
	}
	(void)fclose(stream);
	return file;
}

// A file of tests/video/.
static File read_file(const char *name)
{
	char path[256];
	(void)snprintf(path, sizeof path, "tests/video/%s", name);
	return read_path(path);
}

// ---- What the decoder is ---------------------------------------------------------------------------------------

static void check_build(void)
{
	// FFmpeg's own word of how it was built, which is the build's way of configuring it for this machine.
	const char *const how = avcodec_configuration();
	app_log("video: FFmpeg was configured with: %s", how);
	check("video: a decoder opens, and the log says which FFmpeg it is", video_check());
	check("video: FFmpeg is under the LGPL", strncmp(avcodec_license(), "LGPL", 4) == 0 &&
		!strstr(how, "--enable-gpl") && !strstr(how, "--enable-nonfree"));
	check("video: it holds the H.264 decoder and no other", avcodec_find_decoder(AV_CODEC_ID_H264) != NULL &&
		avcodec_find_decoder(AV_CODEC_ID_HEVC) == NULL && avcodec_find_decoder(AV_CODEC_ID_MPEG2VIDEO) == NULL &&
		avcodec_find_decoder(AV_CODEC_ID_MJPEG) == NULL);
}

// ---- The playlists ---------------------------------------------------------------------------------------------

static HlsPlaylist playlist;

static bool read_playlist(const char *name, const char *address)
{
	const File file = read_file(name);
	const bool read = file.count > 0 && hls_playlist_read((const char *)file.bytes, file.count, address, &playlist);
	free(file.bytes);
	return read;
}

static bool read_text(const char *text, const char *address)
{
	return hls_playlist_read(text, strlen(text), address, &playlist);
}

static bool same(const char *text, const char *wanted)
{
	return strcmp(text, wanted) == 0;
}

static void check_playlists(void)
{
	// Iowa's, as its server sent them.
	const char *const iowa = "https://video.iowadot.gov/hls/siouxcity/sctv11lb/playlist.m3u8";
	bool read = read_playlist("iowa_master.m3u8", iowa);
	check("playlist: Iowa's first is a list of variants", read && playlist.master && playlist.segment_count == 0);
	check("playlist: its variant's address is taken against the playlist's",
		read && same(playlist.variant, "https://video.iowadot.gov/hls/siouxcity/sctv11lb/stream.m3u8"));
	check("playlist: the variant is 480 by 270", read && playlist.variant_width == 480 && playlist.variant_height == 270);
	read = read_playlist("iowa_media.m3u8", "https://video.iowadot.gov/hls/siouxcity/sctv11lb/stream.m3u8");
	check("playlist: Iowa's second is a list of segments, not ended, not encrypted",
		read && !playlist.master && !playlist.ended && !playlist.encrypted);
	check("playlist: it names its init file",
		read && same(playlist.init, "https://video.iowadot.gov/hls/siouxcity/sctv11lb/e2576137e664_init.mp4"));
	check("playlist: it has seven segments, numbered from 2539",
		read && playlist.segment_count == 7 && playlist.segments[0].number == 2539 &&
			playlist.segments[6].number == 2545);
	check("playlist: the last is segment 2545's address",
		read && playlist.segment_count == 7 &&
			same(playlist.segments[6].url, "https://video.iowadot.gov/hls/siouxcity/sctv11lb/e2576137e664_seg2545.mp4"));
	check("playlist: a segment is 2.2 s and the target 2",
		read && playlist.segment_count == 7 && fabs(playlist.segments[0].seconds - 2.20002) < 1e-9 &&
			fabs(playlist.segments[6].seconds - 2.2) < 1e-9 && playlist.target_seconds == 2.0);

	// Caltrans's.
	const char *const caltrans = "https://wzmedia.dot.ca.gov/D7/CCTV-196.stream/playlist.m3u8";
	read = read_playlist("caltrans_master.m3u8", caltrans);
	check("playlist: Caltrans's variant is its chunk list, 1280 by 720",
		read && playlist.master && playlist.variant_width == 1280 && playlist.variant_height == 720 &&
			same(playlist.variant, "https://wzmedia.dot.ca.gov/D7/CCTV-196.stream/chunklist_w578199269.m3u8"));
	read = read_playlist("caltrans_media.m3u8",
		"https://wzmedia.dot.ca.gov/D7/CCTV-196.stream/chunklist_w578199269.m3u8");
	check("playlist: Caltrans's chunk list has three segments from 34213 and no init file",
		read && !playlist.master && playlist.segment_count == 3 && playlist.segments[0].number == 34213 &&
			playlist.segments[2].number == 34215 && playlist.init[0] == '\0');
	check("playlist: the third is 10.001 s, the target 11",
		read && playlist.segment_count == 3 && fabs(playlist.segments[2].seconds - 10.001) < 1e-9 &&
			playlist.target_seconds == 11.0 &&
			same(playlist.segments[2].url, "https://wzmedia.dot.ca.gov/D7/CCTV-196.stream/media_w578199269_34215.ts"));

	// Made up: four variants, of which the one of least bandwidth isn't H.264; a quoted value with a comma in it
	// before the values wanted; and the three ways an address can be relative.
	const char *const base = "https://cams.example/live/cam1/master.m3u8?session=1#top";
	read = read_text("#EXTM3U\n"
		"#EXT-X-STREAM-INF:BANDWIDTH=900000,CODECS=\"hvc1.1.6.L93.B0,mp4a.40.2\",RESOLUTION=640x360\n"
		"hevc/low.m3u8\n"
		"#EXT-X-STREAM-INF:BANDWIDTH=2500000,RESOLUTION=1920x1080,CODECS=\"avc1.640028,mp4a.40.2\"\n"
		"../high/index.m3u8?token=a\n"
		"#EXT-X-STREAM-INF:CODECS=\"avc1.4d001f,mp4a.40.2\",RESOLUTION=1280x720,BANDWIDTH=1200000\n"
		"/abs/./mid.m3u8\n"
		"#EXT-X-STREAM-INF:AVERAGE-BANDWIDTH=1,BANDWIDTH=5000000,CODECS=\"avc1.640028\"\n"
		"https://other.example/top.m3u8\n", base);
	check("playlist: of four variants, the least bandwidth that is H.264",
		read && playlist.master && same(playlist.variant, "https://cams.example/abs/mid.m3u8") &&
			playlist.variant_width == 1280 && playlist.variant_height == 720);
	read = read_text("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=2500000\n../high/./a/../index.m3u8?token=a/../b\n", base);
	check("playlist: an address with .. in it, and a query kept as it is",
		read && same(playlist.variant, "https://cams.example/live/high/index.m3u8?token=a/../b"));
	read = read_text("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1\n//mirror.example/cam.m3u8\n", base);
	check("playlist: an address that starts with the host",
		read && same(playlist.variant, "https://mirror.example/cam.m3u8"));
	read = read_text("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1\n../../../../up.m3u8\n", base);
	check("playlist: an address with more .. than the path has folders stays under the host",
		read && same(playlist.variant, "https://cams.example/up.m3u8"));
	read = read_text("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1\ncam.m3u8\n", "https://bare.example");
	check("playlist: against an address with no path", read && same(playlist.variant, "https://bare.example/cam.m3u8"));

	// Made up: twenty segments, lines that end as Windows ends them, a key that is none, and an end.
	static char text[4096];
	size_t length = (size_t)snprintf(text, sizeof text, "\xEF\xBB\xBF#EXTM3U\r\n#EXT-X-TARGETDURATION:6\r\n"
		"#EXT-X-MEDIA-SEQUENCE:100\r\n#EXT-X-KEY:METHOD=NONE\r\n"
		"#EXT-X-MAP:BYTERANGE=\"700@0\",URI=\"../init/v1.mp4\"\r\n");
	for (uint32_t i = 0; i < 20 && length < sizeof text - 64; i++)
		length += (size_t)snprintf(text + length, sizeof text - length, "#EXTINF:6.006,a title, with a comma\r\n"
			"seg%u.m4s\r\n", 100 + i);
	length += (size_t)snprintf(text + length, sizeof text - length, "#EXT-X-ENDLIST\r\n");
	read = hls_playlist_read(text, length, "https://cams.example/live/cam1/list.m3u8", &playlist);
	check("playlist: of twenty segments the last sixteen are kept, with their numbers",
		read && playlist.segment_count == HLS_SEGMENTS_MAX && playlist.segments[0].number == 104 &&
			playlist.segments[15].number == 119 &&
			same(playlist.segments[0].url, "https://cams.example/live/cam1/seg104.m4s") &&
			same(playlist.segments[15].url, "https://cams.example/live/cam1/seg119.m4s"));
	check("playlist: it has ended, isn't encrypted, and its init file is a folder up",
		read && playlist.ended && !playlist.encrypted && same(playlist.init, "https://cams.example/live/init/v1.mp4") &&
			fabs(playlist.segments[15].seconds - 6.006) < 1e-9 && playlist.target_seconds == 6.0);

	// A key that is one.
	read = read_text("#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"https://keys.example/k\"\n#EXTINF:4,\na.ts\n",
		"https://cams.example/list.m3u8");
	check("playlist: a key says it is encrypted", read && playlist.encrypted && playlist.segment_count == 1);

	// An address too long to keep is left out, and the segments after it keep their numbers.
	length = (size_t)snprintf(text, sizeof text, "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:7\n#EXTINF:4,\na.ts\n#EXTINF:4,\n");
	for (uint32_t i = 0; i < 600; i++)
		text[length++] = 'x';
	length += (size_t)snprintf(text + length, sizeof text - length, ".ts\n#EXTINF:4,\nc.ts\n");
	read = hls_playlist_read(text, length, "https://cams.example/list.m3u8", &playlist);
	check("playlist: a segment whose address doesn't fit is left out and the next keeps its number",
		read && playlist.segment_count == 2 && playlist.segments[0].number == 7 && playlist.segments[1].number == 9 &&
			same(playlist.segments[1].url, "https://cams.example/c.ts"));
	// A list cut off in the middle of a line, in a block of its own size.
	const char *const whole = "#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:3\n#EXTINF:4.5,\nfirst.ts\n#EXTINF:4.5,\nsecond.ts\n";
	bool cuts_sound = true;
	for (size_t cut = 0; cut <= strlen(whole); cut++) {
		char *const part = (char *)exactly((const uint8_t *)whole, cut);
		const bool taken = hls_playlist_read(part, cut, "https://cams.example/list.m3u8", &playlist);
		// It is a playlist from its first line's end on, and never has more than the two segments.
		cuts_sound = cuts_sound && taken == (cut >= 7) && playlist.segment_count <= 2 &&
			(cut < strlen(whole) - 1 || playlist.segment_count == 2);
		free(part);
	}
	check("playlist: one cut off anywhere is read as far as it goes", cuts_sound);

	// What isn't a playlist.
	check("playlist: a page of HTML isn't one", !read_text("<html><body>404</body></html>\n", base));
	check("playlist: nothing isn't one", !read_text("", base) && !hls_playlist_read(NULL, 0, base, &playlist));
	check("playlist: a tag that isn't the first line doesn't make one", !read_text("\n#EXTM3U\n#EXTINF:1,\na.ts\n", base));
}

// ---- The access units ------------------------------------------------------------------------------------------

typedef struct {
	uint8_t *bytes;
	size_t count;
	double seconds;
	bool key;
} Unit;

// A segment's units, each kept in a block of its own size, and whether each started as a unit does.
typedef struct {
	Unit units[UNITS_MAX];
	int count;
	bool started;
	int stop_after;
} Units;

static Units iowa_units;
static Units caltrans_units;
static Units made_units;

static bool take_unit(void *context, const HlsUnit *unit)
{
	Units *const units = context;
	if (units->count >= UNITS_MAX)
		return false;
	const bool starts = unit->count > 4 && unit->bytes[0] == 0 && unit->bytes[1] == 0 &&
		(unit->bytes[2] == 1 || (unit->bytes[2] == 0 && unit->bytes[3] == 1));
	units->started = units->started && starts;
	units->units[units->count] = (Unit){ exactly(unit->bytes, unit->count), unit->count, unit->seconds, unit->key };
	units->count++;
	return units->stop_after == 0 || units->count < units->stop_after;
}

static void units_clear(Units *units)
{
	for (int i = 0; i < units->count; i++)
		free(units->units[i].bytes);
	memset(units, 0, sizeof *units);
	units->started = true;
}

// Whether an access unit has a NAL unit of a kind in it.
static bool has_nal(const Unit *unit, uint32_t kind)
{
	for (size_t at = 0; at + 3 < unit->count; at++) {
		if (unit->bytes[at] == 0 && unit->bytes[at + 1] == 0 && unit->bytes[at + 2] == 1 &&
			(unit->bytes[at + 3] & 0x1Fu) == kind)
			return true;
	}
	return false;
}

// What a sample is known to be, from its playlist and from having been looked at byte by byte.
typedef struct {
	const char *name;
	// The segment's length as its playlist has it, and the camera's pictures a second.
	double segment_seconds;
	double rate;
	int units;
	int keys;
	int key_every;
	// The first unit's time, in the stream's 90,000ths of a second.
	double first_ticks;
	int width;
	int height;
} Wanted;

static const Wanted IOWA = { "Iowa's fragmented MP4", 2.2, 15.0, 33, 1, 0, 504810799.0, 480, 270 };
static const Wanted CALTRANS = { "Caltrans's transport stream", 10.0, 15.0, 150, 5, 30, 5250079172.0, 1280, 720 };

static void check_units(const Wanted *wanted, const Units *units, int result)
{
	const int count = units->count;
	app_log("demux: %s: %d units, the first at %.4f s", wanted->name, result, count ? units->units[0].seconds : 0.0);
	checkf(result == count && count == wanted->units, "demux: %s has %d units", wanted->name, wanted->units);
	checkf(count == (int)lround(wanted->segment_seconds * wanted->rate),
		"demux: %s: that is its %.1f s at %.0f pictures a second", wanted->name, wanted->segment_seconds, wanted->rate);
	checkf(units->started, "demux: %s: every unit starts with a start code", wanted->name);
	checkf(count > 0 && units->units[0].key && has_nal(&units->units[0], 7) && has_nal(&units->units[0], 8) &&
		has_nal(&units->units[0], 5), "demux: %s: the first unit is a key frame with its parameter sets",
		wanted->name);
	int keys = 0;
	bool keys_placed = true;
	bool rising = true;
	bool paced = true;
	size_t bytes = 0;
	for (int i = 0; i < count; i++) {
		const Unit *const unit = &units->units[i];
		keys += unit->key;
		keys_placed = keys_placed && unit->key == has_nal(unit, 5) &&
			unit->key == (wanted->key_every ? i % wanted->key_every == 0 : i == 0);
		bytes += unit->count;
		if (i > 0) {
			const double step = unit->seconds - units->units[i - 1].seconds;
			rising = rising && step > 0.0;
			// A fifteenth of a second, give or take a tenth of that.
			paced = paced && fabs(step - 1.0 / wanted->rate) < 0.1 / wanted->rate;
		}
	}
	checkf(keys == wanted->keys && keys_placed, "demux: %s has %d key frames, where they are known to be",
		wanted->name, wanted->keys);
	checkf(count > 0 && fabs(units->units[0].seconds - wanted->first_ticks / 90000.0) < 1e-6,
		"demux: %s: the first unit's time is the stream's own, %.4f s", wanted->name, wanted->first_ticks / 90000.0);
	checkf(count > 1 && rising && paced, "demux: %s: the times rise by a fifteenth of a second", wanted->name);
	app_log("demux: %s: %zu bytes of H.264 in all", wanted->name, bytes);
}

static File iowa_init;
static File iowa_segment;
static File caltrans_segment;

static void check_demux(void)
{
	iowa_init = read_file("iowa_init.mp4");
	iowa_segment = read_file("iowa_segment.mp4");
	caltrans_segment = read_file("caltrans_segment.ts");
	check("demux: the samples are there", iowa_init.count == 685 && iowa_segment.count == 56721 &&
		caltrans_segment.count == 140812);
	if (!iowa_init.count || !iowa_segment.count || !caltrans_segment.count)
		return;

	HlsDemux *demux = hls_demux_open();
	check("demux: opens", demux != NULL);
	units_clear(&iowa_units);
	check("demux: a fragment before its init file is refused",
		hls_demux_segment(demux, iowa_segment.bytes, iowa_segment.count, take_unit, &iowa_units) == -1 &&
			iowa_units.count == 0);
	check("demux: a fragment isn't an init file", !hls_demux_init(demux, iowa_segment.bytes, iowa_segment.count));
	check("demux: Iowa's init file has H.264 in it", hls_demux_init(demux, iowa_init.bytes, iowa_init.count));
	int result = hls_demux_segment(demux, iowa_segment.bytes, iowa_segment.count, take_unit, &iowa_units);
	check_units(&IOWA, &iowa_units, result);
	// The same again gives the same: nothing of the last segment is left in the way.
	units_clear(&made_units);
	result = hls_demux_segment(demux, iowa_segment.bytes, iowa_segment.count, take_unit, &made_units);
	bool again = result == iowa_units.count && made_units.count == iowa_units.count;
	for (int i = 0; again && i < made_units.count; i++)
		again = made_units.units[i].count == iowa_units.units[i].count &&
			memcmp(made_units.units[i].bytes, iowa_units.units[i].bytes, made_units.units[i].count) == 0;
	check("demux: the same fragment again gives the same units", again);
	// A callback that has had enough ends it.
	units_clear(&made_units);
	made_units.stop_after = 5;
	result = hls_demux_segment(demux, iowa_segment.bytes, iowa_segment.count, take_unit, &made_units);
	check("demux: a callback that says stop is given no more", result == 5 && made_units.count == 5);
	hls_demux_close(demux);

	demux = hls_demux_open();
	units_clear(&caltrans_units);
	result = hls_demux_segment(demux, caltrans_segment.bytes, caltrans_segment.count, take_unit, &caltrans_units);
	check_units(&CALTRANS, &caltrans_units, result);
	units_clear(&made_units);
	made_units.stop_after = 5;
	result = hls_demux_segment(demux, caltrans_segment.bytes, caltrans_segment.count, take_unit, &made_units);
	check("demux: and so for a transport stream", result == 5 && made_units.count == 5);
	hls_demux_close(demux);
	hls_demux_close(NULL);
}

// ---- A transport stream made here ------------------------------------------------------------------------------

// The check at the end of a table's section, CRC-32/MPEG-2, worked out apart from the app's.
static uint32_t section_sum(const uint8_t *bytes, size_t count)
{
	uint32_t sum = 0xFFFFFFFFu;
	for (size_t i = 0; i < count; i++) {
		for (int bit = 7; bit >= 0; bit--) {
			const uint32_t in = bytes[i] >> bit & 1u;
			const uint32_t out = sum >> 31;
			sum <<= 1;
			if (in != out)
				sum ^= 0x04C11DB7u;
		}
	}
	return sum;
}

typedef struct {
	uint8_t bytes[96 * TS_PACKET];
	size_t count;
} Stream;

// Adds a payload as packets of one number: the first marked as a start, and as a place a decoder can start if so
// asked, and the last filled out with an adaptation field of stuffing.
static void stream_add(Stream *stream, uint32_t pid, const uint8_t *payload, size_t count, bool marked)
{
	bool first = true;
	while (first || count > 0) {
		if (stream->count + TS_PACKET > sizeof stream->bytes)
			return;
		uint8_t *const packet = stream->bytes + stream->count;
		const size_t room = first && marked ? 182 : 184;
		const size_t taken = count < room ? count : room;
		const size_t field = 184 - taken;
		packet[0] = 0x47;
		packet[1] = (uint8_t)((first ? 0x40u : 0u) | pid >> 8);
		packet[2] = (uint8_t)pid;
		packet[3] = (uint8_t)((field ? 0x30u : 0x10u) | (stream->count / TS_PACKET & 15u));
		if (field > 0)
			packet[4] = (uint8_t)(field - 1);
		if (field > 1) {
			packet[5] = first && marked ? 0x40 : 0x00;
			memset(packet + 6, 0xFF, field - 2);
		}
		memcpy(packet + 4 + field, payload, taken);
		payload += taken;
		count -= taken;
		stream->count += TS_PACKET;
		first = false;
	}
}

// Adds a table's section, with the byte before it that says it starts at once and its check after it.
static void stream_add_section(Stream *stream, uint32_t pid, const uint8_t *section, size_t count)
{
	uint8_t bytes[64] = { 0 };
	memcpy(bytes + 1, section, count);
	const uint32_t sum = section_sum(section, count);
	bytes[1 + count] = (uint8_t)(sum >> 24);
	bytes[2 + count] = (uint8_t)(sum >> 16);
	bytes[3 + count] = (uint8_t)(sum >> 8);
	bytes[4 + count] = (uint8_t)sum;
	stream_add(stream, pid, bytes, count + 5, false);
}

// Adds an access unit as a PES packet with its time.
static void stream_add_unit(Stream *stream, uint32_t pid, const uint8_t *unit, size_t count, uint64_t ticks,
	bool marked)
{
	uint8_t bytes[1024];
	const size_t length = 8 + count;
	const uint8_t header[14] = { 0, 0, 1, 0xE0, (uint8_t)(length >> 8), (uint8_t)length, 0x80, 0x80, 5,
		(uint8_t)(0x21u | (ticks >> 30 & 7u) << 1), (uint8_t)(ticks >> 22), (uint8_t)(1u | (ticks >> 15 & 0x7Fu) << 1),
		(uint8_t)(ticks >> 7), (uint8_t)(1u | (ticks & 0x7Fu) << 1) };
	memcpy(bytes, header, sizeof header);
	memcpy(bytes + sizeof header, unit, count);
	stream_add(stream, pid, bytes, sizeof header + count, marked);
}

// An access unit of the test's own making: a delimiter, parameter sets if asked for, and a slice of a kind, long
// enough to go over three packets. Nothing could decode it.
static size_t make_unit(uint8_t *unit, bool sets, uint8_t slice, uint8_t fill)
{
	static const uint8_t DELIMITER[] = { 0, 0, 0, 1, 0x09, 0xF0 };
	static const uint8_t SETS[] = { 0, 0, 0, 1, 0x67, 0x4D, 0x00, 0x1F, 0x55, 0, 0, 0, 1, 0x68, 0xEE, 0x3C, 0x80 };
	size_t count = 0;
	memcpy(unit, DELIMITER, sizeof DELIMITER);
	count += sizeof DELIMITER;
	if (sets) {
		memcpy(unit + count, SETS, sizeof SETS);
		count += sizeof SETS;
	}
	const uint8_t start[] = { 0, 0, 1, slice };
	memcpy(unit + count, start, sizeof start);
	count += sizeof start;
	memset(unit + count, fill, 400);
	return count + 400;
}

static void check_made_stream(void)
{
	// The tables: one programme, whose table is in the packets numbered 0x30, and in that a stream of sound, then
	// the H.264 in the packets numbered 0x41, with descriptors to step over before each.
	static const uint8_t PAT[] = { 0x00, 0xB0, 0x0D, 0x00, 0x01, 0xC1, 0x00, 0x00, 0x00, 0x01, 0xE0, 0x30 };
	static const uint8_t PMT[] = { 0x02, 0xB0, 0x1C, 0x00, 0x01, 0xC1, 0x00, 0x00, 0xE0, 0x41, 0xF0, 0x02, 0x05, 0x00,
		0x0F, 0xE0, 0x40, 0xF0, 0x03, 0x0A, 0x01, 0x00, 0x1B, 0xE0, 0x41, 0xF0, 0x00 };
	static Stream stream;
	static uint8_t units[4][512];
	size_t counts[4];
	memset(&stream, 0, sizeof stream);
	// The clock is 33 bits and goes round between the second unit and the third.
	const uint64_t round = (uint64_t)1 << 33;
	const uint64_t ticks[4] = { round - 6000, round - 3000, 0, 3000 };
	counts[0] = make_unit(units[0], true, 0x65, 0x51);
	counts[1] = make_unit(units[1], false, 0x41, 0x52);
	counts[2] = make_unit(units[2], true, 0x41, 0x53);
	counts[3] = make_unit(units[3], true, 0x41, 0x54);
	stream_add_section(&stream, 0, PAT, sizeof PAT);
	stream_add_section(&stream, 0x30, PMT, sizeof PMT);
	stream_add_unit(&stream, 0x41, units[0], counts[0], ticks[0], false);
	// Sound's packets among the video's are none of its business.
	stream_add(&stream, 0x40, units[1], 300, false);
	stream_add_unit(&stream, 0x41, units[1], counts[1], ticks[1], false);
	// Parameter sets and a mark make a place to start of a picture that isn't an IDR; the sets alone don't.
	stream_add_unit(&stream, 0x41, units[2], counts[2], ticks[2], true);
	stream_add_unit(&stream, 0x41, units[3], counts[3], ticks[3], false);

	HlsDemux *const demux = hls_demux_open();
	units_clear(&made_units);
	const int result = hls_demux_segment(demux, stream.bytes, stream.count, take_unit, &made_units);
	bool whole = result == 4 && made_units.count == 4;
	for (int i = 0; whole && i < 4; i++)
		whole = made_units.units[i].count == counts[i] && memcmp(made_units.units[i].bytes, units[i], counts[i]) == 0;
	check("demux: a stream made here gives its four units back, byte for byte", whole);
	check("demux: a key frame is an IDR picture, or one marked as a start that has its parameter sets",
		whole && made_units.units[0].key && !made_units.units[1].key && made_units.units[2].key &&
			!made_units.units[3].key);
	bool timed = whole && fabs(made_units.units[0].seconds - (double)(round - 6000) / 90000.0) < 1e-6;
	for (int i = 1; timed && i < 4; i++)
		timed = fabs(made_units.units[i].seconds - made_units.units[i - 1].seconds - 3000.0 / 90000.0) < 1e-6;
	check("demux: the times go on rising when the stream's clock goes round", timed);

	// The next segment has no tables before its video, and is still read; its clock goes on from the last.
	static Stream next;
	memset(&next, 0, sizeof next);
	stream_add_unit(&next, 0x41, units[0], counts[0], 6000, false);
	stream_add_unit(&next, 0x41, units[1], counts[1], 9000, false);
	units_clear(&made_units);
	check("demux: a segment with no tables is read by the last one's",
		hls_demux_segment(demux, next.bytes, next.count, take_unit, &made_units) == 2 && made_units.count == 2 &&
			fabs(made_units.units[0].seconds - (double)(round + 6000) / 90000.0) < 1e-6);
	hls_demux_close(demux);

	// A fresh one knows nothing of where the video is.
	HlsDemux *const fresh = hls_demux_open();
	units_clear(&made_units);
	check("demux: and by itself is refused",
		hls_demux_segment(fresh, next.bytes, next.count, take_unit, &made_units) == -1 && made_units.count == 0);
	// A table whose check is wrong is no table.
	stream.bytes[4 + 184 - 1] ^= 0x01;
	check("demux: a table whose check is wrong is passed over",
		hls_demux_segment(fresh, stream.bytes, stream.count, take_unit, &made_units) == -1 && made_units.count == 0);
	stream.bytes[4 + 184 - 1] ^= 0x01;
	// Packets out of step: after three packets of nothing and five bytes that belong to no packet, the stream's
	// own are found all the same. It is told to be a transport stream by how it starts, hence the three.
	enum { BEFORE = 3 * TS_PACKET + 5 };
	static uint8_t junk[BEFORE + sizeof stream.bytes];
	memset(junk, 0xFF, BEFORE);
	junk[0] = junk[TS_PACKET] = junk[2 * TS_PACKET] = 0x47;
	junk[1] = junk[TS_PACKET + 1] = junk[2 * TS_PACKET + 1] = 0x1F;
	memcpy(junk + BEFORE, stream.bytes, stream.count);
	units_clear(&made_units);
	const int found = hls_demux_segment(fresh, junk, BEFORE + stream.count, take_unit, &made_units);
	check("demux: packets that are out of step are found again", found == 4 && made_units.count == 4);
	hls_demux_close(fresh);

	// A picture in several PES packets: a sender whose packets say their length has 65,535 bytes a packet at the
	// most, and cuts a longer picture into several with one time, of which only the first starts as a unit does.
	// New South Wales's waterway cameras' sender does, and their pictures are all longer than that.
	static Stream cut;
	memset(&cut, 0, sizeof cut);
	stream_add_section(&cut, 0, PAT, sizeof PAT);
	stream_add_section(&cut, 0x30, PMT, sizeof PMT);
	stream_add_unit(&cut, 0x41, units[0], 150, 3000, false);
	const size_t second_at = cut.count;
	stream_add_unit(&cut, 0x41, units[0] + 150, 200, 3000, false);
	stream_add_unit(&cut, 0x41, units[0] + 350, counts[0] - 350, 3000, false);
	stream_add_unit(&cut, 0x41, units[1], counts[1], 6000, false);
	// A unit of two slices, cut where the second starts: by its time, and its having no delimiter, the second
	// packet is still the unit's.
	static uint8_t pair[1024];
	const size_t first_slice = make_unit(pair, false, 0x41, 0x55);
	const uint8_t second_slice[] = { 0, 0, 1, 0x41 };
	memcpy(pair + first_slice, second_slice, sizeof second_slice);
	memset(pair + first_slice + sizeof second_slice, 0x56, 100);
	const size_t pair_count = first_slice + sizeof second_slice + 100;
	stream_add_unit(&cut, 0x41, pair, first_slice, 9000, false);
	stream_add_unit(&cut, 0x41, pair + first_slice, pair_count - first_slice, 9000, false);
	stream_add_unit(&cut, 0x41, units[3], counts[3], 12000, false);
	HlsDemux *const joiner = hls_demux_open();
	units_clear(&made_units);
	const int joined = hls_demux_segment(joiner, cut.bytes, cut.count, take_unit, &made_units);
	check("demux: a picture that comes in three PES packets is one unit, byte for byte, and so is the next",
		joined == 4 && made_units.count == 4 && made_units.units[0].count == counts[0] &&
			memcmp(made_units.units[0].bytes, units[0], counts[0]) == 0 && made_units.units[0].key &&
			made_units.units[1].count == counts[1] && memcmp(made_units.units[1].bytes, units[1], counts[1]) == 0);
	check("demux: a packet of a unit's own time that has no delimiter is more of it, though it starts as a NAL unit",
		joined == 4 && made_units.count == 4 && made_units.units[2].count == pair_count &&
			memcmp(made_units.units[2].bytes, pair, pair_count) == 0 && made_units.units[3].count == counts[3] &&
			fabs(made_units.units[2].seconds - 0.1) < 1e-6);
	// With the second of the three packets lost part of the way, the third isn't added to the first: what is
	// given of that picture is its start alone, and the next is whole.
	cut.bytes[second_at + TS_PACKET] = 0;
	units_clear(&made_units);
	const int broken = hls_demux_segment(joiner, cut.bytes, cut.count, take_unit, &made_units);
	check("demux: after a packet that is lost nothing more is added to the unit it was part of",
		broken == 4 && made_units.count == 4 && made_units.units[0].count == 150 &&
			memcmp(made_units.units[0].bytes, units[0], 150) == 0 && made_units.units[1].count == counts[1] &&
			memcmp(made_units.units[1].bytes, units[1], counts[1]) == 0);
	hls_demux_close(joiner);
}

// ---- The decoder -----------------------------------------------------------------------------------------------

// What decoding a list of units came to.
typedef struct {
	int pictures;
	int late;
	int refused;
	int width;
	int height;
	bool one_size;
	bool timed;
	bool full_range;
	// A sum over every sample of every picture, which is the same wherever FFmpeg decodes the same stream.
	uint64_t sum;
	// Of the last picture's luma: the least, the greatest and how far it is from flat.
	int darkest;
	int lightest;
	double spread;
	// The most two pictures in a row differ by, a sample, on average.
	double jump;
	double ms;
	double ms_slowest;
	size_t memory;
	// The last picture as colours: whether it is opaque all over, how far its green goes, and the time taken at
	// each step.
	bool opaque;
	int green_range;
	double ms_colours[3];
} Decoded;

static void colours_of(const VideoPicture *picture, Decoded *decoded)
{
	static const int STEPS[3] = { 1, 2, 4 };
	decoded->opaque = true;
	for (int i = 0; i < 3; i++) {
		const int width = picture->width / STEPS[i];
		const int height = picture->height / STEPS[i];
		uint32_t *const argb = malloc((size_t)width * (size_t)height * sizeof *argb);
		if (!argb)
			return;
		// The first call makes the tables, so it isn't the one timed.
		video_to_argb(picture, STEPS[i], argb, width, height);
		const double before = now_ms();
		for (int turn = 0; turn < 8; turn++)
			video_to_argb(picture, STEPS[i], argb, width, height);
		decoded->ms_colours[i] = (now_ms() - before) / 8.0;
		uint32_t least = 255;
		uint32_t most = 0;
		for (size_t at = 0; at < (size_t)width * (size_t)height; at++) {
			const uint32_t green = argb[at] >> 8 & 0xFFu;
			decoded->opaque = decoded->opaque && argb[at] >> 24 == 0xFFu;
			least = green < least ? green : least;
			most = green > most ? green : most;
		}
		if (i == 0)
			decoded->green_range = (int)(most - least);
		free(argb);
	}
}

// Whether decode_all has its decoder leave the blocks' edges unsmoothed (video_quick).
static bool decode_quick;

// Decodes a list of units with a decoder of its own, told to skip so much.
static Decoded decode_all(const Units *units, int skip, bool colours)
{
	Decoded decoded = { .one_size = true, .timed = true };
	const size_t before = in_use();
	Video *const video = video_open();
	if (!video) {
		decoded.refused = units->count;
		return decoded;
	}
	video_skip(video, skip);
	video_quick(video, decode_quick);
	uint8_t *last = NULL;
	size_t last_size = 0;
	VideoPicture picture = { 0 };
	bool have = false;
	for (int i = 0; i < units->count; i++) {
		const Unit *const unit = &units->units[i];
		const double start = now_ms();
		const int result = video_decode(video, unit->bytes, unit->count, unit->seconds, &picture);
		const double took = now_ms() - start;
		decoded.ms += took;
		decoded.ms_slowest = took > decoded.ms_slowest ? took : decoded.ms_slowest;
		decoded.late += result == 0;
		decoded.refused += result < 0;
		have = result == 1;
		if (!have)
			continue;
		if (decoded.pictures == 0) {
			decoded.width = picture.width;
			decoded.height = picture.height;
			decoded.full_range = picture.full_range;
			last_size = (size_t)picture.width * (size_t)picture.height;
			last = calloc(last_size, 1);
		}
		decoded.pictures++;
		decoded.one_size = decoded.one_size && picture.width == decoded.width && picture.height == decoded.height;
		if (!decoded.one_size || !last)
			break;
		// With nothing skipped and no picture late, a picture's time is its own unit's.
		decoded.timed = decoded.timed && (skip != 0 || decoded.late != 0 || picture.seconds == unit->seconds);
		decoded.sum = video_sum(decoded.sum, &picture);
		// How far this picture is from the last, and the last for the next.
		double differs = 0.0;
		for (int y = 0; y < picture.height; y++) {
			const uint8_t *const row = picture.plane[0] + (ptrdiff_t)y * picture.stride[0];
			uint8_t *const kept = last + (size_t)y * (size_t)picture.width;
			for (int x = 0; x < picture.width; x++)
				differs += abs((int)row[x] - (int)kept[x]);
			memcpy(kept, row, (size_t)picture.width);
		}
		differs /= (double)last_size;
		if (decoded.pictures > 1 && differs > decoded.jump)
			decoded.jump = differs;
	}
	if (last && decoded.pictures > 0) {
		double total = 0.0;
		double squares = 0.0;
		decoded.darkest = 255;
		for (size_t at = 0; at < last_size; at++) {
			const int sample = last[at];
			decoded.darkest = sample < decoded.darkest ? sample : decoded.darkest;
			decoded.lightest = sample > decoded.lightest ? sample : decoded.lightest;
			total += sample;
			squares += (double)sample * sample;
		}
		const double mean = total / (double)last_size;
		decoded.spread = sqrt(squares / (double)last_size - mean * mean);
	}
	// What the decoder holds, without the test's own copy of a picture.
	const size_t after = in_use();
	decoded.memory = after > before + last_size ? after - before - last_size : 0;
	if (colours && have)
		colours_of(&picture, &decoded);
	free(last);
	video_close(video);
	return decoded;
}

static Decoded check_decode(const Wanted *wanted, const Units *units)
{
	const Decoded decoded = decode_all(units, 0, true);
	app_log("video: %s: %d pictures of %dx%d from %d units, %d late, %d refused", wanted->name, decoded.pictures,
		decoded.width, decoded.height, units->count, decoded.late, decoded.refused);
	app_log("video: %s: %.3f ms a picture, the slowest %.3f ms, %.1f ms in all", wanted->name,
		decoded.pictures ? decoded.ms / decoded.pictures : 0.0, decoded.ms_slowest, decoded.ms);
	app_log("video: %s: the last picture's luma is %d to %d, %.1f from flat; two in a row differ by %.2f at the most;"
		" %s range; the sum of them all is %016" PRIx64, wanted->name, decoded.darkest, decoded.lightest,
		decoded.spread, decoded.jump, decoded.full_range ? "full" : "limited", decoded.sum);
	app_log("video: %s: as colours %.3f ms whole, %.3f ms every second sample, %.3f ms every fourth", wanted->name,
		decoded.ms_colours[0], decoded.ms_colours[1], decoded.ms_colours[2]);
	if (decoded.memory)
		app_log("video: %s: the decoder holds %zu KB", wanted->name, decoded.memory >> 10);
	checkf(units->count > 0 && decoded.refused == 0 && decoded.late == 0 && decoded.pictures == units->count,
		"video: %s: every unit gives its picture", wanted->name);
	checkf(decoded.one_size && decoded.width == wanted->width && decoded.height == wanted->height,
		"video: %s: the pictures are %d by %d", wanted->name, wanted->width, wanted->height);
	checkf(decoded.pictures > 0 && decoded.timed, "video: %s: each picture has its unit's time", wanted->name);
	checkf(decoded.lightest - decoded.darkest >= 64 && decoded.spread >= 3.0,
		"video: %s: a picture isn't flat", wanted->name);
	checkf(decoded.pictures > 1 && decoded.jump < 12.0, "video: %s: a picture is like the one before it", wanted->name);
	checkf(decoded.opaque && decoded.green_range >= 64, "video: %s: as colours it is opaque and not flat",
		wanted->name);
	// Again, by another decoder: the same pictures to the last bit.
	const Decoded again = decode_all(units, 0, false);
	if (wanted == &IOWA)
		check("video: Iowa's pictures sum to what the console is held to (VIDEO_SAMPLE_SUM)",
			decoded.sum == VIDEO_SAMPLE_SUM);
	checkf(again.pictures == decoded.pictures && again.sum == decoded.sum && decoded.sum != 0,
		"video: %s: decoded again, the pictures are the same", wanted->name);
	// Skipping all but key frames gives the key frames, and skipping what nothing refers to gives no fewer.
	const Decoded keys = decode_all(units, 2, false);
	const Decoded referred = decode_all(units, 1, false);
	app_log("video: %s: %d pictures with all but key frames skipped, %.3f ms a unit; %d with the frames nothing"
		" refers to skipped", wanted->name, keys.pictures, units->count ? keys.ms / units->count : 0.0,
		referred.pictures);
	checkf(keys.pictures == wanted->keys && keys.refused == 0, "video: %s: all but key frames skipped leaves %d",
		wanted->name, wanted->keys);
	checkf(referred.pictures >= wanted->keys && referred.pictures <= units->count && referred.refused == 0,
		"video: %s: skipping what nothing refers to leaves the key frames at the least", wanted->name);
	return decoded;
}

// ---- Colours ---------------------------------------------------------------------------------------------------

enum { FLAT_WIDTH = 16, FLAT_HEIGHT = 8 };

static uint8_t flat_planes[3][FLAT_WIDTH * FLAT_HEIGHT];

// A picture of one colour.
static VideoPicture flat(uint8_t luma, uint8_t cb, uint8_t cr, bool full_range)
{
	memset(flat_planes[0], luma, sizeof flat_planes[0]);
	memset(flat_planes[1], cb, sizeof flat_planes[1]);
	memset(flat_planes[2], cr, sizeof flat_planes[2]);
	return (VideoPicture){ .plane = { flat_planes[0], flat_planes[1], flat_planes[2] },
		.stride = { FLAT_WIDTH, FLAT_WIDTH / 2, FLAT_WIDTH / 2 }, .width = FLAT_WIDTH, .height = FLAT_HEIGHT,
		.full_range = full_range };
}

static uint32_t colour_of(uint8_t luma, uint8_t cb, uint8_t cr, bool full_range)
{
	const VideoPicture picture = flat(luma, cb, cr, full_range);
	uint32_t argb[FLAT_WIDTH * FLAT_HEIGHT];
	memset(argb, 0x5A, sizeof argb);
	video_to_argb(&picture, 1, argb, FLAT_WIDTH, FLAT_HEIGHT);
	for (size_t at = 1; at < FLAT_WIDTH * FLAT_HEIGHT; at++) {
		if (argb[at] != argb[0])
			return 0;
	}
	return argb[0];
}

static void check_colours(void)
{
	// BT.601, 16 to 235: 126 is the middle grey, 16 black and 235 white, and what is past either is neither
	// darker nor lighter.
	check("colours: mid-grey is grey", colour_of(126, 128, 128, false) == 0xFF808080u);
	check("colours: 16 is black and 235 white", colour_of(16, 128, 128, false) == 0xFF000000u &&
		colour_of(235, 128, 128, false) == 0xFFFFFFFFu);
	check("colours: under 16 and over 235 are black and white too", colour_of(0, 128, 128, false) == 0xFF000000u &&
		colour_of(255, 128, 128, false) == 0xFFFFFFFFu);
	const uint32_t red = colour_of(81, 90, 240, false);
	const uint32_t green = colour_of(145, 54, 34, false);
	const uint32_t blue = colour_of(41, 240, 110, false);
	app_log("colours: red, green and blue come to %08X, %08X and %08X", (unsigned)red, (unsigned)green, (unsigned)blue);
	check("colours: red is red", red >> 24 == 0xFF && (red >> 16 & 0xFF) >= 250 && (red >> 8 & 0xFF) <= 5 &&
		(red & 0xFF) <= 5);
	check("colours: green is green", (green >> 16 & 0xFF) <= 5 && (green >> 8 & 0xFF) >= 250 && (green & 0xFF) <= 5);
	check("colours: blue is blue", (blue >> 16 & 0xFF) <= 5 && (blue >> 8 & 0xFF) <= 5 && (blue & 0xFF) >= 250);
	// A picture that says it uses the whole range is taken at its word.
	check("colours: full range is taken as it is", colour_of(128, 128, 128, true) == 0xFF808080u &&
		colour_of(0, 128, 128, true) == 0xFF000000u && colour_of(255, 128, 128, true) == 0xFFFFFFFFu &&
		colour_of(16, 128, 128, true) == 0xFF101010u);

	// Every sample its own: each step's texels are the whole picture's at every such sample.
	VideoPicture picture = flat(0, 128, 128, false);
	for (size_t at = 0; at < FLAT_WIDTH * FLAT_HEIGHT; at++) {
		flat_planes[0][at] = (uint8_t)(16 + at);
		flat_planes[1][at] = (uint8_t)(100 + 3 * (at % 19));
		flat_planes[2][at] = (uint8_t)(160 - 5 * (at % 13));
	}
	uint32_t whole[FLAT_WIDTH * FLAT_HEIGHT];
	video_to_argb(&picture, 1, whole, FLAT_WIDTH, FLAT_HEIGHT);
	bool distinct = whole[0] != whole[1] && whole[0] != whole[FLAT_WIDTH];
	bool stepped = true;
	for (int step = 2; step <= 4; step += 2) {
		uint32_t part[FLAT_WIDTH * FLAT_HEIGHT / 4 + 1];
		const int width = FLAT_WIDTH / step;
		const int height = FLAT_HEIGHT / step;
		part[width * height] = 0x12345678u;
		video_to_argb(&picture, step, part, width, height);
		for (int y = 0; y < height; y++) {
			for (int x = 0; x < width; x++)
				stepped = stepped && part[x + y * width] == whole[x * step + y * step * FLAT_WIDTH];
		}
		stepped = stepped && part[width * height] == 0x12345678u;
	}
	check("colours: every second and every fourth sample are the whole picture's own", distinct && stepped);
	// More asked for than the picture has: black past it, and nothing written past what was asked for.
	enum { WIDE = FLAT_WIDTH + 4, TALL = FLAT_HEIGHT + 2 };
	uint32_t wide[WIDE * TALL + 1];
	memset(wide, 0x5A, sizeof wide);
	video_to_argb(&picture, 1, wide, WIDE, TALL);
	bool past = wide[WIDE * TALL] == 0x5A5A5A5Au;
	for (int y = 0; y < TALL; y++) {
		for (int x = 0; x < WIDE; x++) {
			const bool inside = x < FLAT_WIDTH && y < FLAT_HEIGHT;
			past = past && wide[x + y * WIDE] == (inside ? whole[x + y * FLAT_WIDTH] : 0xFF000000u);
		}
	}
	check("colours: what is asked for past the picture is black", past);
	// A picture with a stride wider than itself, and of an odd size.
	picture.width = 11;
	picture.height = 5;
	uint32_t odd[11 * 5];
	video_to_argb(&picture, 1, odd, 11, 5);
	bool strided = true;
	for (int y = 0; y < 5; y++) {
		for (int x = 0; x < 11; x++)
			strided = strided && odd[x + y * 11] == whole[x + y * FLAT_WIDTH];
	}
	check("colours: a picture narrower than its rows are long", strided);
}

// ---- What is cut off, and what isn't video ---------------------------------------------------------------------

// The units of a segment that is whole, and whether the ones now given are the same ones, in order.
typedef struct {
	const Units *whole;
	int given;
	bool same;
} Compared;

static bool compare_unit(void *context, const HlsUnit *unit)
{
	Compared *const compared = context;
	const int i = compared->given++;
	if (i >= compared->whole->count) {
		compared->same = false;
		return true;
	}
	const Unit *const whole = &compared->whole->units[i];
	compared->same = compared->same && unit->count == whole->count && unit->seconds == whole->seconds &&
		unit->key == whole->key && memcmp(unit->bytes, whole->bytes, whole->count) == 0;
	return true;
}

static bool count_unit(void *context, const HlsUnit *unit)
{
	int *const count = context;
	// Every byte of it is read, so that a unit that isn't all there is seen by the compiler's checks.
	uint32_t sum = 0;
	for (size_t at = 0; at < unit->count; at++)
		sum += unit->bytes[at];
	*count += sum != UINT32_MAX;
	return true;
}

// A demultiplexer ready for a sample: Iowa's has read its init file.
static HlsDemux *demux_for(const Wanted *wanted)
{
	HlsDemux *const demux = hls_demux_open();
	if (demux && wanted == &IOWA)
		(void)hls_demux_init(demux, iowa_init.bytes, iowa_init.count);
	return demux;
}

// The first `cut` bytes of a segment, in a block of that size: what comes of it, and whether that is some of the
// whole segment's units, the same and in order.
static bool cut_sound(const Wanted *wanted, const File *segment, const Units *whole, size_t cut, int *given)
{
	uint8_t *const part = exactly(segment->bytes, cut);
	HlsDemux *const demux = demux_for(wanted);
	Compared compared = { whole, 0, true };
	const int result = hls_demux_segment(demux, part, cut, compare_unit, &compared);
	hls_demux_close(demux);
	free(part);
	*given = compared.given;
	return compared.same && compared.given <= whole->count &&
		(result == compared.given || (result == -1 && compared.given == 0));
}

static void check_cut(const Wanted *wanted, const File *segment, const Units *whole)
{
	// Cut at every length for the first packets and boxes, and then here and there to the end.
	bool sound = true;
	int given = 0;
	int cuts = 0;
	for (size_t cut = 0; cut < segment->count; cut += cut < 1200 ? 1 : 97 + chance() % 211) {
		sound = sound && cut_sound(wanted, segment, whole, cut, &given);
		cuts++;
	}
	checkf(sound, "cut off: %s cut at %d places gives only whole units, the same ones", wanted->name, cuts);
	const bool half = cut_sound(wanted, segment, whole, segment->count / 2, &given);
	checkf(half && given > 0 && given < whole->count, "cut off: half of %s gives some of its units, %d", wanted->name,
		given);
	const bool nearly = cut_sound(wanted, segment, whole, segment->count - 1, &given);
	checkf(nearly && given >= whole->count - 1, "cut off: %s a byte short loses its last unit at the most",
		wanted->name);
	const bool all = cut_sound(wanted, segment, whole, segment->count, &given);
	checkf(all && given == whole->count, "cut off: %s whole gives them all", wanted->name);
}

// A segment with some of its bytes changed, here and there or all in its first part, many times over: nothing is
// asked of what comes out but that it is come by without a byte read that isn't there.
static void check_spoiled(const Wanted *wanted, const File *segment, size_t first_part)
{
	int runs = 0;
	int units = 0;
	int refused = 0;
	for (int turn = 0; turn < 300; turn++) {
		uint8_t *const copy = exactly(segment->bytes, segment->count);
		const size_t reach = turn % 2 ? first_part : segment->count;
		const uint32_t changes = 1 + chance() % (turn % 2 ? 6 : 200);
		for (uint32_t i = 0; i < changes; i++)
			copy[chance() % reach] = (uint8_t)(chance() % 5 == 0 ? 0xFF : chance());
		HlsDemux *const demux = demux_for(wanted);
		int count = 0;
		const int result = hls_demux_segment(demux, copy, segment->count, count_unit, &count);
		hls_demux_close(demux);
		free(copy);
		runs++;
		units += count;
		refused += result < 0;
	}
	app_log("spoiled: %s with bytes changed, %d times: %d units given in all, %d times refused", wanted->name, runs,
		units, refused);
	checkf(runs == 300, "spoiled: %s with bytes changed is gone through to its end", wanted->name);
}

// The place of a box's four letters in a file, or 0.
static size_t find_letters(const File *file, const char *letters)
{
	for (size_t at = 4; at + 4 <= file->count; at++) {
		if (memcmp(file->bytes + at, letters, 4) == 0)
			return at;
	}
	return 0;
}

static uint32_t get32(const uint8_t *at)
{
	return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
}

static void put32(uint8_t *at, uint32_t value)
{
	at[0] = (uint8_t)(value >> 24);
	at[1] = (uint8_t)(value >> 16);
	at[2] = (uint8_t)(value >> 8);
	at[3] = (uint8_t)value;
}

// Iowa's fragment with one number in it made a lie: how many units come of it.
static int lied(size_t at, uint32_t value)
{
	uint8_t *const copy = exactly(iowa_segment.bytes, iowa_segment.count);
	put32(copy + at, value);
	HlsDemux *const demux = demux_for(&IOWA);
	int count = 0;
	const int result = hls_demux_segment(demux, copy, iowa_segment.count, count_unit, &count);
	hls_demux_close(demux);
	free(copy);
	return result < 0 ? result : count;
}

static void check_lies(void)
{
	const size_t trun = find_letters(&iowa_segment, "trun");
	const size_t moof = find_letters(&iowa_segment, "moof");
	const size_t mdat = find_letters(&iowa_segment, "mdat");
	check("lies: Iowa's fragment has the boxes it is known to", moof == 4 && trun > moof && mdat > trun);
	if (!trun || !moof || !mdat)
		return;
	// After a run's letters: its flags, how many samples, where its bytes start, and for each sample how long it
	// plays, its size and its flags.
	check("lies: a run that says it has four thousand million samples has none", lied(trun + 8, 0xFFFFFFFFu) == 0);
	check("lies: a run of 34 samples, one more than its table has room for, has none", lied(trun + 8, 34) == 0);
	check("lies: a run of 20 samples has 20", lied(trun + 8, 20) == 20);
	check("lies: a first sample said to be four thousand million bytes, and so all after it, are passed over",
		lied(trun + 20, 0xFFFFFFFFu) == 0);
	check("lies: a first sample said to be one byte isn't a unit, and neither is what follows it",
		lied(trun + 20, 1) < 33);
	check("lies: bytes said to start before the file does give nothing", lied(trun + 12, 0x80000000u) == 0);
	check("lies: bytes said to start at the file's end give nothing", lied(trun + 12, (uint32_t)iowa_segment.count) == 0);
	check("lies: a fragment said to be longer than the file is no fragment", lied(moof - 4, 0x7FFFFFFFu) == -1);
	check("lies: a fragment said to be shorter than its own start is none", lied(moof - 4, 4) == -1);
	// The first sample's first NAL unit said to be longer than the sample.
	const uint32_t data = get32(iowa_segment.bytes + trun + 12);
	check("lies: a NAL unit said to be longer than its sample loses that sample only",
		data + 4 < iowa_segment.count && lied(data, 0x00FFFFFFu) == 32);

	// An init file with numbers changed: read to its end, whatever comes of it.
	int taken = 0;
	for (int turn = 0; turn < 2000; turn++) {
		uint8_t *const copy = exactly(iowa_init.bytes, iowa_init.count);
		const uint32_t changes = 1 + chance() % 4;
		for (uint32_t i = 0; i < changes; i++)
			copy[chance() % iowa_init.count] = (uint8_t)(chance() % 4 == 0 ? 0xFF : chance());
		HlsDemux *const demux = hls_demux_open();
		if (hls_demux_init(demux, copy, iowa_init.count)) {
			int count = 0;
			(void)hls_demux_segment(demux, iowa_segment.bytes, iowa_segment.count, count_unit, &count);
			taken++;
		}
		hls_demux_close(demux);
		free(copy);
	}
	app_log("lies: of 2,000 init files with bytes changed, %d were still taken", taken);
	bool cut = true;
	for (size_t count = 0; count < iowa_init.count; count++) {
		uint8_t *const part = exactly(iowa_init.bytes, count);
		HlsDemux *const demux = hls_demux_open();
		cut = cut && !hls_demux_init(demux, part, count);
		hls_demux_close(demux);
		free(part);
	}
	check("lies: an init file cut off anywhere is refused", cut);
}

static void check_refusals(void)
{
	// What isn't video at all.
	enum { JUNK = 64 << 10 };
	uint8_t *const junk = malloc(JUNK);
	if (!junk)
		return;
	for (size_t at = 0; at < JUNK; at++)
		junk[at] = (uint8_t)chance();
	HlsDemux *demux = hls_demux_open();
	int count = 0;
	check("refused: bytes of chance are no segment",
		hls_demux_segment(demux, junk, JUNK, count_unit, &count) == -1 && count == 0);
	check("refused: nor is nothing", hls_demux_segment(demux, junk, 0, count_unit, &count) == -1 &&
		hls_demux_segment(demux, NULL, 0, count_unit, &count) == -1 && count == 0);
	check("refused: nor a page of text", hls_demux_segment(demux, (const uint8_t *)"<html><body>404 Not Found</body>"
		"</html>\n", 40, count_unit, &count) == -1 && count == 0);
	// Bytes of chance in the shape of a transport stream's packets, and in that of an MP4's boxes.
	for (size_t at = 0; at < JUNK; at += TS_PACKET)
		junk[at] = 0x47;
	const int packets = hls_demux_segment(demux, junk, JUNK, count_unit, &count);
	memcpy(junk + 4, "moof", 4);
	put32(junk, 4000);
	memcpy(junk + 4004, "mdat", 4);
	const int boxes = hls_demux_segment(demux, junk, JUNK, count_unit, &count);
	check("refused: nor bytes of chance in packets, nor in boxes", packets == -1 && boxes == -1 && count == 0);
	hls_demux_close(demux);

	// The decoder: bytes of chance aren't a picture, and after them the stream is decoded as before.
	const uint32_t before = video_complaints();
	check("video: FFmpeg had nothing to say against the samples", before == 0);
	Video *const video = video_open();
	check("video: a decoder opens", video != NULL);
	if (!video) {
		free(junk);
		return;
	}
	VideoPicture picture = { 0 };
	uint8_t *const part = exactly(junk + 1000, 3000);
	const int chance_result = video_decode(video, part, 3000, 0.0, &picture);
	free(part);
	check("refused: bytes of chance are no picture", chance_result != 1);
	check("refused: nor is nothing", video_decode(video, junk, 0, 0.0, &picture) == -1 &&
		video_decode(video, NULL, 100, 0.0, &picture) == -1 && video_decode(NULL, junk, 100, 0.0, &picture) == -1);
	// A key frame cut off at every tenth of its length, each in a block of its own size.
	const Unit *const key = &caltrans_units.units[0];
	int cut_pictures = 0;
	for (int tenth = 1; tenth < 10 && caltrans_units.count > 0; tenth++) {
		const size_t cut = key->count * (size_t)tenth / 10;
		uint8_t *const some = exactly(key->bytes, cut);
		cut_pictures += video_decode(video, some, cut, 0.0, &picture) == 1;
		free(some);
	}
	app_log("refused: a key frame cut off at nine lengths gave %d pictures; FFmpeg has had %u things to say",
		cut_pictures, (unsigned)(video_complaints() - before));
	check("refused: FFmpeg's complaints reach the log", video_complaints() > before);
	// A unit with bytes changed, many times over.
	for (int turn = 0; turn < 200 && caltrans_units.count > 0; turn++) {
		const Unit *const unit = &caltrans_units.units[turn % caltrans_units.count];
		uint8_t *const copy = exactly(unit->bytes, unit->count);
		const uint32_t changes = 1 + chance() % 40;
		for (uint32_t i = 0; i < changes; i++)
			copy[chance() % unit->count] = (uint8_t)chance();
		(void)video_decode(video, copy, unit->count, 0.0, &picture);
		free(copy);
	}
	// And then the stream itself, from its key frame.
	int pictures = 0;
	for (int i = 0; i < caltrans_units.count; i++) {
		const Unit *const unit = &caltrans_units.units[i];
		pictures += video_decode(video, unit->bytes, unit->count, unit->seconds, &picture) == 1;
	}
	app_log("refused: after all that the same decoder gave %d pictures of the stream's %d units", pictures,
		caltrans_units.count);
	// A decoder that has seen pictures out of order may keep some back from then on, sixteen at the most.
	check("refused: after all that, the decoder decodes the stream from its key frame",
		caltrans_units.count > 0 && pictures >= caltrans_units.count - 16 && picture.width == CALTRANS.width &&
			picture.height == CALTRANS.height);
	video_close(video);
	video_close(NULL);
	video_skip(NULL, 2);
	free(junk);
}

// ---- A camera that is live as this runs ------------------------------------------------------------------------

// The build fetches, if it can, what the app would of one of New South Wales's waterway cameras (build.yml,
// "Test the video"): where the stream is, its two playlists and a segment, into the folder VIDEO_LIVE names.
// Those streams are 1920 by 1080 and four pictures a second, which no sample kept here is, and they are the
// only live video of Australia the app has. Nothing of them is kept. With none fetched there is nothing to
// check, as a camera may be down; with one fetched, the app's own code has to read it.
static void check_live(void)
{
	static Units live_units;
	const char *const folder = getenv("VIDEO_LIVE");
	char path[512];
	(void)snprintf(path, sizeof path, "%s/address.txt", folder ? folder : "");
	File address = folder ? read_path(path) : (File){ NULL, 0 };
	(void)snprintf(path, sizeof path, "%s/master.m3u8", folder ? folder : "");
	const File master = folder ? read_path(path) : (File){ NULL, 0 };
	(void)snprintf(path, sizeof path, "%s/chunks.m3u8", folder ? folder : "");
	const File chunks = folder ? read_path(path) : (File){ NULL, 0 };
	(void)snprintf(path, sizeof path, "%s/segment.ts", folder ? folder : "");
	const File segment = folder ? read_path(path) : (File){ NULL, 0 };
	if (!address.count || !master.count || !chunks.count || !segment.count) {
		app_log("live: no segment of a live camera was fetched for this run, so none is checked");
		free(address.bytes);
		free(master.bytes);
		free(chunks.bytes);
		free(segment.bytes);
		return;
	}
	// The address as text, without the line's end.
	char stream[HLS_URL_MAX] = { 0 };
	for (size_t at = 0; at < address.count && at + 1 < sizeof stream && address.bytes[at] > ' '; at++)
		stream[at] = (char)address.bytes[at];
	const bool is_master = hls_playlist_read((const char *)master.bytes, master.count, stream, &playlist) &&
		playlist.master && playlist.variant[0] != 0 && !playlist.encrypted;
	const uint32_t said_width = playlist.variant_width;
	const uint32_t said_height = playlist.variant_height;
	char variant[HLS_URL_MAX];
	memcpy(variant, playlist.variant, sizeof variant);
	check("live: the stream's first playlist names a variant of it", is_master);
	const bool is_list = hls_playlist_read((const char *)chunks.bytes, chunks.count, variant, &playlist) &&
		!playlist.master && playlist.segment_count > 0 && !playlist.encrypted && playlist.init[0] == 0;
	check("live: the variant's playlist lists segments, a transport stream's, not encrypted", is_list);
	double listed_seconds = 0.0;
	for (uint32_t i = 0; i < playlist.segment_count; i++)
		listed_seconds += playlist.segments[i].seconds;
	app_log("live: the variant is said to be %ux%u; its list has %u segments of %.1f s on average, %s", said_width,
		said_height, playlist.segment_count, playlist.segment_count ? listed_seconds / playlist.segment_count : 0.0,
		playlist.ended ? "and has ended" : "and goes on");
	HlsDemux *const demux = hls_demux_open();
	units_clear(&live_units);
	const int result = demux ? hls_demux_segment(demux, segment.bytes, segment.count, take_unit, &live_units) : -1;
	int keys = 0;
	for (int i = 0; i < live_units.count; i++)
		keys += live_units.units[i].key;
	const double span = live_units.count > 1 ?
		live_units.units[live_units.count - 1].seconds - live_units.units[0].seconds : 0.0;
	size_t longest = 0;
	for (int i = 0; i < live_units.count; i++)
		longest = live_units.units[i].count > longest ? live_units.units[i].count : longest;
	app_log("live: a segment of %zu KB has %d units, %d of them key frames, over %.1f s; the longest is %zu KB",
		segment.count >> 10, live_units.count, keys, span, longest >> 10);
	check("live: the segment is taken apart into its units, the first a key frame", result > 0 &&
		result == live_units.count && live_units.started && live_units.units[0].key);
	if (result > 0) {
		const uint32_t before = video_complaints();
		const Decoded whole = decode_all(&live_units, 0, true);
		const uint32_t complaints = video_complaints() - before;
		// A picture that reaches the decoder cut short has it complain: with only the first PES packet taken of
		// each picture, as the first builds did, it complained of every one of these.
		app_log("live: FFmpeg complained %u times of its %d units", (unsigned)complaints, live_units.count);
		check("live: FFmpeg complains of fewer than a tenth of its units, as it does of one that comes cut short",
			complaints * 10 < (uint32_t)live_units.count);
		decode_quick = true;
		const Decoded quick = decode_all(&live_units, 0, false);
		decode_quick = false;
		const Decoded only_keys = decode_all(&live_units, 2, false);
		app_log("live: %d pictures of %dx%d from %d units, %d late, %d refused; %.2f ms a picture, the slowest %.2f; "
			"with the blocks' edges left %.2f ms; the decoder holds %zu KB; as colours %.2f ms whole and %.2f at "
			"half its size; with all but key frames skipped %d pictures, %.2f ms a unit", whole.pictures, whole.width,
			whole.height, live_units.count, whole.late, whole.refused,
			whole.pictures ? whole.ms / whole.pictures : 0.0, whole.ms_slowest,
			quick.pictures ? quick.ms / quick.pictures : 0.0, whole.memory >> 10, whole.ms_colours[0],
			whole.ms_colours[1], only_keys.pictures, live_units.count ? only_keys.ms / live_units.count : 0.0);
		// A stream whose pictures come out of order gives the first few late, and keeps the last few.
		check("live: its units decode to pictures of one size, no larger than the app takes, none refused",
			whole.refused == 0 && whole.one_size && whole.pictures > 0 &&
			whole.pictures + whole.late == live_units.count && whole.width > 0 && whole.width <= 1920 &&
			whole.height > 0 && whole.height <= 1088);
		// Not held to anything: at night a harbour is next to black.
		app_log("live: the last picture's luma is %d to %d, %.1f from flat; two in a row differ by %.2f at the most",
			whole.darkest, whole.lightest, whole.spread, whole.jump);
		check("live: with the blocks' edges left the same pictures come, and with all but key frames skipped the "
			"key frames", quick.refused == 0 && quick.pictures == whole.pictures && only_keys.refused == 0 &&
			only_keys.pictures >= 1 && only_keys.pictures <= whole.pictures);
	}
	if (demux)
		hls_demux_close(demux);
	units_clear(&live_units);
	free(address.bytes);
	free(master.bytes);
	free(chunks.bytes);
	free(segment.bytes);
}

int main(void)
{
	check_build();
	check_playlists();
	check_demux();
	check_made_stream();
	check_colours();
	if (iowa_units.count > 0 && caltrans_units.count > 0) {
		const Decoded small = check_decode(&IOWA, &iowa_units);
		const Decoded large = check_decode(&CALTRANS, &caltrans_units);
		if (small.memory && large.memory > small.memory && large.width > small.width) {
			// A straight line through the two, by the pictures' pixels: a guess, as how many pictures a
			// decoder holds is the stream's to say.
			const double small_pixels = (double)small.width * small.height;
			const double large_pixels = (double)large.width * large.height;
			const double slope = ((double)large.memory - (double)small.memory) / (large_pixels - small_pixels);
			const double guess = (double)small.memory + slope * (1920.0 * 1080.0 - small_pixels);
			app_log("video: by those two a decoder of 1920x1080 would hold about %.0f MB, %.1f bytes a pixel",
				guess / 1048576.0, slope);
		}
		check_cut(&IOWA, &iowa_segment, &iowa_units);
		check_cut(&CALTRANS, &caltrans_segment, &caltrans_units);
		check_spoiled(&IOWA, &iowa_segment, 492);
		check_spoiled(&CALTRANS, &caltrans_segment, 3 * TS_PACKET);
		check_lies();
		check_refusals();
		check_live();
	} else {
		check("video: there are units to decode", false);
	}
	units_clear(&iowa_units);
	units_clear(&caltrans_units);
	units_clear(&made_units);
	free(iowa_init.bytes);
	free(iowa_segment.bytes);
	free(caltrans_segment.bytes);
	app_log_checks();
	return failed ? 1 : 0;
}
