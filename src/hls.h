// HTTP Live Streaming, with no xsdk call and no library in it: how a traffic camera's video comes. A playlist is a
// few lines of text that name either a stream's variants or, a variant's own, its last few segments, each some
// seconds of video in a file; and a segment is one of two kinds, an MPEG transport stream or a fragment of an
// MP4, which this takes apart into the H.264 access units it holds, a picture each, in the order a decoder wants
// them (src/video.h). Everything here comes from the network, so every length a file gives is held against what
// is left of the file before anything is read by it.
#ifndef APP_HLS_H
#define APP_HLS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { HLS_URL_MAX = 512, HLS_SEGMENTS_MAX = 16 };

// A segment: where it is, how long it plays, and its number in the stream, which goes up by one a segment.
typedef struct {
	char url[HLS_URL_MAX];
	double seconds;
	uint64_t number;
} HlsSegment;

typedef struct {
	// A list of variants; `variant` is the one to take: the least BANDWIDTH of those whose CODECS, if it is
	// said, has H.264 in it, and of them all if none has.
	bool master;
	// Absolute.
	char variant[HLS_URL_MAX];
	// From RESOLUTION, 0 if not said.
	uint32_t variant_width, variant_height;
	// An EXT-X-KEY other than NONE: can't be shown.
	bool encrypted;
	// EXT-X-ENDLIST: no more segments will come.
	bool ended;
	double target_seconds;
	// EXT-X-MAP's URI, absolute; "" for MPEG-TS.
	char init[HLS_URL_MAX];
	// The last HLS_SEGMENTS_MAX of the list, oldest first.
	HlsSegment segments[HLS_SEGMENTS_MAX];
	uint32_t segment_count;
} HlsPlaylist;

// Reads a playlist's text; `address` is where it was fetched from, which relative addresses are taken against
// (also ones that start with `/`, and ones with `..`). False if it isn't a playlist. A variant or a segment whose
// address is longer than HLS_URL_MAX is left out, a segment's number with it.
bool hls_playlist_read(const char *text, size_t length, const char *address, HlsPlaylist *playlist);

// An access unit of H.264, Annex B, start codes before each NAL unit: its bytes, which are the demultiplexer's and
// good until the call that gave them returns; when it is to be shown, in seconds of the stream's own clock; and
// whether a decoder can start at it: it holds an IDR picture, or, in a transport stream, is marked as a place to
// start and comes with its parameter sets.
typedef struct {
	const uint8_t *bytes;
	size_t count;
	double seconds;
	bool key;
} HlsUnit;

// What a stream's segments share: a fragmented MP4's init file, a transport stream's tables, and the clock.
typedef struct HlsDemux HlsDemux;

// NULL if there is no memory.
HlsDemux *hls_demux_open(void);
void hls_demux_close(HlsDemux *demux);
// A fragmented MP4's init file, the one EXT-X-MAP names: false if it has no H.264 video in it.
bool hls_demux_init(HlsDemux *demux, const uint8_t *init, size_t count);
// Goes through one segment, told apart by its bytes, and calls `unit` for each access unit of its H.264 video;
// `unit` returning false ends it. The number of units given, or -1 if it is neither kind or holds no H.264. Of a
// segment that was cut off, the units that are whole are given.
int hls_demux_segment(HlsDemux *demux, const uint8_t *segment, size_t count,
	bool (*unit)(void *context, const HlsUnit *unit), void *context);

#endif
