#include "hls.h"

#include <stdlib.h>
#include <string.h>

enum {
	// A transport stream is packets of this many bytes, each starting with the same one.
	TS_PACKET = 188,
	TS_SYNC = 0x47,
	// The packets numbered 0 hold the table of the stream's programmes, which says which packets hold a
	// programme's own table, and that says which hold its H.264. A table's section is 1,024 bytes at the most
	// and 12 at the least: three bytes of what it is and how long, five of whose it is, and four of a check.
	PID_PAT = 0,
	TABLE_PAT = 0,
	TABLE_PMT = 2,
	STREAM_H264 = 0x1B,
	SECTION_MAX = 1024,
	SECTION_LEAST = 12,
	// A packet of the video itself, a PES packet, starts with nine bytes: 00 00 01, the stream's number, a
	// length, two bytes of flags, and how long the rest of its header is. Its time is in 90,000ths of a second
	// and 33 bits, so it goes round every 26.5 hours.
	PES_HEADER = 9,
	CLOCK_BITS = 33,
	// The kinds of NAL unit that matter here: a picture's slices are 1 to 5, 5 those of an IDR picture, which
	// a decoder can start at; the parameter sets of the sequence and of the picture; and the delimiter that
	// may come first in an access unit.
	NAL_SLICE = 1,
	NAL_IDR = 5,
	NAL_SPS = 7,
	NAL_AUD = 9,
	// The largest access unit taken, which is some eight times a key picture of 1080p from a camera, and
	// the most the parameter sets of an init file may come to as Annex B.
	UNIT_MAX = 4 << 20,
	SETS_MAX = 2048,
	// In an MP4, a video sample entry has this many bytes before the boxes inside it (ISO/IEC 14496-12, 12.1.3).
	VISUAL_ENTRY = 78,
	// The flags of a track fragment's header, of which fields follow, and of a run of samples.
	TFHD_BASE = 0x1,
	TFHD_DESCRIPTION = 0x2,
	TFHD_DURATION = 0x8,
	TFHD_SIZE = 0x10,
	TFHD_BASE_IS_MOOF = 0x20000,
	TRUN_OFFSET = 0x1,
	TRUN_FIRST_FLAGS = 0x4,
	TRUN_DURATION = 0x100,
	TRUN_SIZE = 0x200,
	TRUN_FLAGS = 0x400,
	TRUN_SHIFT = 0x800,
	// More samples than this in one run aren't a camera's few seconds.
	RUN_SAMPLES_MAX = 1 << 20,
};

static const double CLOCK_HZ = 90000.0;
static const uint8_t START_CODE[4] = { 0, 0, 0, 1 };

// A table's section, which may come in more than one packet.
typedef struct {
	uint8_t bytes[SECTION_MAX];
	size_t count;
} Section;

struct HlsDemux {
	// What a fragmented MP4's init file said: the video track's number, how many of its clock's units a second
	// is, how many bytes say how long a NAL unit is, what a sample is taken to be where a fragment doesn't say,
	// and the parameter sets, as Annex B.
	bool configured;
	uint32_t track;
	uint32_t timescale;
	uint32_t length_bytes;
	uint32_t default_duration;
	uint32_t default_size;
	uint8_t sets[SETS_MAX];
	size_t sets_count;
	// Where the track's next fragment starts in time, if it doesn't say.
	uint64_t next_time;
	// A transport stream: which packets hold the programme's table and which its H.264, -1 while not known,
	// kept from a segment to the next for one that doesn't say; the tables being put together; and the time of
	// the last unit, with the rounds the clock has gone.
	int pmt_pid;
	int video_pid;
	Section pat;
	Section pmt;
	bool timed;
	int64_t clock;
	// The access unit being put together: a transport stream's PES packet, header and all, or an MP4's sample
	// as Annex B. Whether one is open, whether its first packet was marked as a place to start, and whether it
	// has been given up as too long.
	uint8_t *unit;
	size_t unit_count;
	size_t unit_room;
	bool unit_open;
	bool unit_marked;
	bool unit_bad;
	// A transport stream's access unit, which may come in more PES packets than one: a sender whose PES
	// packets say their length has 65,535 bytes a packet at the most, and cuts a longer picture into several
	// with one time, of which only the first starts as an access unit does. Its bytes so far, without the
	// packets' headers; its time, if its first packet had one; whether that packet was marked, and started
	// with a delimiter; whether one is being put together; and whether something after it was lost, so that
	// nothing more is added to it.
	uint8_t *whole;
	size_t whole_count;
	size_t whole_room;
	int64_t whole_clock;
	bool whole_timed;
	bool whole_marked;
	bool whole_delimited;
	bool whole_open;
	bool whole_shut;
};

// Whom the units are given to, how many have been, and whether that was the last one wanted.
typedef struct {
	bool (*unit)(void *context, const HlsUnit *unit);
	void *context;
	int given;
	bool stopped;
} Giving;

static uint32_t be16(const uint8_t *at)
{
	return (uint32_t)at[0] << 8 | at[1];
}

static uint32_t be32(const uint8_t *at)
{
	return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
}

static uint64_t be64(const uint8_t *at)
{
	return (uint64_t)be32(at) << 32 | be32(at + 4);
}

// ---- The playlist ----------------------------------------------------------------------------------------------

// A piece of the playlist's text.
typedef struct {
	const char *at;
	size_t count;
} Text;

static bool blank(char letter)
{
	return letter == ' ' || letter == '\t' || letter == '\r';
}

static bool digit(char letter)
{
	return letter >= '0' && letter <= '9';
}

// The text's next line, without the blanks at its ends; false at the text's end.
static bool next_line(const char **at, const char *end, Text *line)
{
	if (*at >= end)
		return false;
	const char *from = *at;
	const char *to = from;
	while (to < end && *to != '\n')
		to++;
	*at = to < end ? to + 1 : end;
	while (from < to && blank(*from))
		from++;
	while (to > from && blank(to[-1]))
		to--;
	line->at = from;
	line->count = (size_t)(to - from);
	return true;
}

// Whether a piece of text starts with a word, and what comes after it if so.
static bool after(Text text, const char *word, Text *rest)
{
	const size_t length = strlen(word);
	if (text.count < length || memcmp(text.at, word, length) != 0)
		return false;
	rest->at = text.at + length;
	rest->count = text.count - length;
	return true;
}

// What a tag's list gives a name, as in NAME=value,OTHER="a value, with a comma": the value without its quotes.
static bool attribute(Text list, const char *name, Text *value)
{
	const size_t name_length = strlen(name);
	const char *at = list.at;
	const char *const end = list.at + list.count;
	while (at < end) {
		while (at < end && (*at == ',' || blank(*at)))
			at++;
		const char *const key = at;
		while (at < end && *at != '=' && *at != ',')
			at++;
		const size_t key_length = (size_t)(at - key);
		// A name with no value says nothing.
		if (at >= end || *at != '=')
			continue;
		at++;
		const char *from = at;
		const char *to = at;
		if (at < end && *at == '"') {
			from = ++at;
			while (at < end && *at != '"')
				at++;
			to = at;
			if (at < end)
				at++;
		} else {
			while (at < end && *at != ',')
				at++;
			to = at;
		}
		if (key_length == name_length && memcmp(key, name, name_length) == 0) {
			value->at = from;
			value->count = (size_t)(to - from);
			return true;
		}
	}
	return false;
}

// The whole number a piece of text starts with, the greatest there is if it is past that, and how many letters
// it took: none if the text starts with no digit.
static size_t whole(Text text, uint64_t *value)
{
	uint64_t result = 0;
	size_t taken = 0;
	for (; taken < text.count && digit(text.at[taken]); taken++) {
		const uint64_t next = (uint64_t)(text.at[taken] - '0');
		result = result > (UINT64_MAX - next) / 10 ? UINT64_MAX : result * 10 + next;
	}
	*value = result;
	return taken;
}

// The number of seconds a piece of text starts with, "2.20002": 0 if it starts with none.
static double decimal(Text text)
{
	double result = 0.0;
	size_t at = 0;
	for (; at < text.count && digit(text.at[at]); at++)
		result = result * 10.0 + (double)(text.at[at] - '0');
	if (at < text.count && text.at[at] == '.') {
		double part = 0.0;
		double scale = 1.0;
		// Sixteen places are all a double has.
		for (at++; at < text.count && digit(text.at[at]) && scale < 1e16; at++) {
			part = part * 10.0 + (double)(text.at[at] - '0');
			scale *= 10.0;
		}
		result += part / scale;
	}
	return result;
}

// Whether an address starts with a scheme and "//", as "https://..." does.
static bool has_scheme(Text address)
{
	size_t at = 0;
	while (at < address.count) {
		const char letter = address.at[at];
		const bool of_scheme = (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') || digit(letter) ||
			letter == '+' || letter == '-' || letter == '.';
		if (!of_scheme)
			break;
		at++;
	}
	return at > 0 && address.count - at >= 3 && address.at[at] == ':' && address.at[at + 1] == '/' &&
		address.at[at + 2] == '/';
}

// Takes the "." and ".." out of a path that starts with '/', in place, as RFC 3986, 5.2.4, has it, and gives its
// new length.
static size_t plain_path(char *path, size_t count)
{
	char *out = path;
	size_t in = 0;
	while (in < count && path[in] == '/') {
		const size_t from = in + 1;
		size_t to = from;
		while (to < count && path[to] != '/')
			to++;
		const size_t length = to - from;
		const bool last = to == count;
		if (length == 1 && path[from] == '.') {
			if (last)
				*out++ = '/';
		} else if (length == 2 && path[from] == '.' && path[from + 1] == '.') {
			// Back over the piece before, to its '/'.
			while (out > path && *--out != '/') {
			}
			if (last)
				*out++ = '/';
		} else {
			*out++ = '/';
			memmove(out, path + from, length);
			out += length;
		}
		in = to;
	}
	return (size_t)(out - path);
}

// An address a playlist gives, made whole against the address the playlist came from. False, and "", if there
// is none or it doesn't fit.
static bool resolve(const char *base, Text reference, char url[HLS_URL_MAX])
{
	url[0] = '\0';
	if (reference.count == 0 || reference.count >= HLS_URL_MAX)
		return false;
	if (has_scheme(reference)) {
		memcpy(url, reference.at, reference.count);
		url[reference.count] = '\0';
		return true;
	}
	// The base's scheme, its host, and its path without what follows a '?' or a '#'.
	const char *const colon = strstr(base, "://");
	if (!colon || colon == base)
		return false;
	const char *path = colon + 3;
	while (*path && *path != '/' && *path != '?' && *path != '#')
		path++;
	const char *path_end = path;
	while (*path_end && *path_end != '?' && *path_end != '#')
		path_end++;
	// How much of the base stays: its scheme for "//host/...", its host too for "/...", and else its path up to
	// its last '/' as well.
	size_t kept = (size_t)(colon - base) + 1;
	bool slash = false;
	const bool with_host = reference.count >= 2 && reference.at[0] == '/' && reference.at[1] == '/';
	if (!with_host && reference.at[0] == '/') {
		kept = (size_t)(path - base);
	} else if (!with_host) {
		const char *last = path_end;
		while (last > path && last[-1] != '/')
			last--;
		kept = (size_t)(last - base);
		// A base with no path at all has no '/' to keep.
		slash = last == path;
	}
	// Room for the ".." that are still in it.
	char work[2 * HLS_URL_MAX];
	if (kept + (slash ? 1 : 0) + reference.count >= sizeof work)
		return false;
	size_t count = 0;
	memcpy(work, base, kept);
	count += kept;
	if (slash)
		work[count++] = '/';
	memcpy(work + count, reference.at, reference.count);
	count += reference.count;
	// Its path, from the first '/' after the host to a '?' or a '#', is made plain.
	size_t from = (size_t)(colon - base) + 3;
	while (from < count && work[from] != '/' && work[from] != '?' && work[from] != '#')
		from++;
	if (from < count && work[from] == '/') {
		size_t to = from;
		while (to < count && work[to] != '?' && work[to] != '#')
			to++;
		const size_t plain = plain_path(work + from, to - from);
		memmove(work + from + plain, work + to, count - to);
		count -= to - from - plain;
	}
	if (count >= HLS_URL_MAX)
		return false;
	memcpy(url, work, count);
	url[count] = '\0';
	return true;
}

// Whether a variant's CODECS has H.264 in it: "avc1.4d0029" or "avc3...".
static bool has_h264(Text codecs)
{
	for (size_t at = 0; at + 4 <= codecs.count; at++) {
		if (memcmp(codecs.at + at, "avc1", 4) == 0 || memcmp(codecs.at + at, "avc3", 4) == 0)
			return true;
	}
	return false;
}

bool hls_playlist_read(const char *text, size_t length, const char *address, HlsPlaylist *playlist)
{
	if (!playlist)
		return false;
	memset(playlist, 0, sizeof *playlist);
	if (!text || !address)
		return false;
	const char *at = text;
	const char *const end = text + length;
	// A byte order mark may come first; the first line says it is a playlist.
	if (length >= 3 && memcmp(text, "\xEF\xBB\xBF", 3) == 0)
		at += 3;
	Text line;
	if (!next_line(&at, end, &line) || line.count != 7 || memcmp(line.at, "#EXTM3U", 7) != 0)
		return false;
	// The variant or the segment the last tag was about, which the next line that is no tag gives the address
	// of; and the best variant so far.
	bool variant_next = false;
	bool segment_next = false;
	uint64_t bandwidth = 0;
	uint32_t width = 0;
	uint32_t height = 0;
	bool showable = false;
	double seconds = 0.0;
	uint64_t best_bandwidth = 0;
	bool best_showable = false;
	uint64_t sequence = 0;
	uint64_t listed = 0;
	while (next_line(&at, end, &line)) {
		Text rest;
		Text value;
		if (line.count == 0)
			continue;
		if (after(line, "#EXT-X-STREAM-INF:", &rest)) {
			variant_next = true;
			segment_next = false;
			bandwidth = UINT64_MAX;
			if (attribute(rest, "BANDWIDTH", &value))
				(void)whole(value, &bandwidth);
			width = 0;
			height = 0;
			if (attribute(rest, "RESOLUTION", &value)) {
				// "1280x720"
				uint64_t across = 0;
				uint64_t down = 0;
				const size_t taken = whole(value, &across);
				if (taken > 0 && taken + 1 < value.count && (value.at[taken] == 'x' || value.at[taken] == 'X')) {
					const Text second = { value.at + taken + 1, value.count - taken - 1 };
					if (whole(second, &down) > 0 && across <= UINT32_MAX && down <= UINT32_MAX) {
						width = (uint32_t)across;
						height = (uint32_t)down;
					}
				}
			}
			showable = !attribute(rest, "CODECS", &value) || has_h264(value);
		} else if (after(line, "#EXTINF:", &rest)) {
			segment_next = true;
			variant_next = false;
			seconds = decimal(rest);
		} else if (after(line, "#EXT-X-TARGETDURATION:", &rest)) {
			playlist->target_seconds = decimal(rest);
		} else if (after(line, "#EXT-X-MEDIA-SEQUENCE:", &rest)) {
			(void)whole(rest, &sequence);
		} else if (after(line, "#EXT-X-MAP:", &rest)) {
			// Without its init file a fragmented MP4 can't be read at all.
			if (!attribute(rest, "URI", &value) || !resolve(address, value, playlist->init))
				return false;
		} else if (after(line, "#EXT-X-KEY:", &rest)) {
			if (attribute(rest, "METHOD", &value) && !(value.count == 4 && memcmp(value.at, "NONE", 4) == 0))
				playlist->encrypted = true;
		} else if (after(line, "#EXT-X-ENDLIST", &rest)) {
			playlist->ended = true;
		} else if (line.at[0] == '#') {
			// A tag that says nothing wanted here, or a comment.
		} else if (variant_next) {
			variant_next = false;
			char url[HLS_URL_MAX];
			const bool better = !playlist->master || (showable && !best_showable) ||
				(showable == best_showable && bandwidth < best_bandwidth);
			if (better && resolve(address, line, url)) {
				playlist->master = true;
				memcpy(playlist->variant, url, strlen(url) + 1);
				playlist->variant_width = width;
				playlist->variant_height = height;
				best_bandwidth = bandwidth;
				best_showable = showable;
			}
		} else if (segment_next) {
			segment_next = false;
			const uint64_t number = sequence + listed;
			listed++;
			HlsSegment segment = { .seconds = seconds, .number = number };
			if (!resolve(address, line, segment.url))
				continue;
			// The list keeps the last of them.
			if (playlist->segment_count == HLS_SEGMENTS_MAX) {
				memmove(playlist->segments, playlist->segments + 1, (HLS_SEGMENTS_MAX - 1) * sizeof segment);
				playlist->segment_count--;
			}
			playlist->segments[playlist->segment_count++] = segment;
		}
	}
	return true;
}

// ---- The access unit being put together ------------------------------------------------------------------------

// Room for so many bytes of an access unit, keeping what it has; false if that is past the most taken or there
// is no memory.
static bool fit(uint8_t **bytes, size_t *held, size_t wanted)
{
	if (wanted > UNIT_MAX)
		return false;
	if (wanted <= *held)
		return true;
	size_t room = *held ? *held : 64 << 10;
	while (room < wanted)
		room *= 2;
	if (room > UNIT_MAX)
		room = UNIT_MAX;
	uint8_t *const grown = realloc(*bytes, room);
	if (!grown)
		return false;
	*bytes = grown;
	*held = room;
	return true;
}

static bool unit_fit(HlsDemux *demux, size_t wanted)
{
	return fit(&demux->unit, &demux->unit_room, wanted);
}

static void give(Giving *giving, const uint8_t *bytes, size_t count, double seconds, bool key)
{
	const HlsUnit unit = { .bytes = bytes, .count = count, .seconds = seconds, .key = key };
	giving->given++;
	if (!giving->unit(giving->context, &unit))
		giving->stopped = true;
}

// ---- A transport stream ----------------------------------------------------------------------------------------

// The check at the end of a table's section (CRC-32/MPEG-2): over a sound section, its own four bytes
// included, it comes to 0.
static uint32_t section_check(const uint8_t *bytes, size_t count)
{
	uint32_t check = 0xFFFFFFFFu;
	for (size_t i = 0; i < count; i++) {
		check ^= (uint32_t)bytes[i] << 24;
		for (uint32_t bit = 0; bit < 8; bit++)
			check = (check & 0x80000000u) ? (check << 1) ^ 0x04C11DB7u : check << 1;
	}
	return check;
}

// Adds what a packet holds to a table's section; true once the section is whole and its check is right, and it
// is then `count` bytes.
static bool section_add(Section *section, const uint8_t *payload, size_t count, bool starts)
{
	if (starts) {
		// A byte says how far on the section starts: what is before it is the end of the one before.
		section->count = 0;
		if (count < 1 || (size_t)payload[0] + 1 > count)
			return false;
		const size_t skipped = (size_t)payload[0] + 1;
		payload += skipped;
		count -= skipped;
	} else if (section->count == 0) {
		return false;
	}
	const size_t room = SECTION_MAX - section->count;
	const size_t taken = count < room ? count : room;
	memcpy(section->bytes + section->count, payload, taken);
	section->count += taken;
	if (section->count < 3)
		return false;
	const size_t length = 3 + (((size_t)section->bytes[1] & 0x0F) << 8 | section->bytes[2]);
	if (length > SECTION_MAX || length < SECTION_LEAST) {
		section->count = 0;
		return false;
	}
	if (section->count < length)
		return false;
	const bool sound = (section->bytes[1] & 0x80) && section_check(section->bytes, length) == 0;
	section->count = sound ? length : 0;
	return sound;
}

// The table of programmes: which packets hold the first programme's own table.
static void read_pat(HlsDemux *demux)
{
	const uint8_t *const bytes = demux->pat.bytes;
	// One that is in force now, not the one to come.
	if (bytes[0] != TABLE_PAT || !(bytes[5] & 1))
		return;
	for (size_t at = 8; at + 4 <= demux->pat.count - 4; at += 4) {
		// Programme 0 is the network's own table.
		if (be16(bytes + at) == 0)
			continue;
		const int pid = (int)(be16(bytes + at + 2) & 0x1FFF);
		if (pid != demux->pmt_pid) {
			demux->pmt_pid = pid;
			demux->video_pid = -1;
			demux->whole_open = false;
			demux->pmt.count = 0;
			demux->unit_open = false;
		}
		return;
	}
}

// A programme's table: which packets hold its H.264, if it has any.
static void read_pmt(HlsDemux *demux)
{
	const uint8_t *const bytes = demux->pmt.bytes;
	const size_t end = demux->pmt.count - 4;
	if (bytes[0] != TABLE_PMT || !(bytes[5] & 1))
		return;
	int video = -1;
	// After the programme's own descriptors, each stream: its kind, its packets' number, and its descriptors.
	size_t at = 12 + (be16(bytes + 10) & 0x0FFF);
	while (at + 5 <= end) {
		if (bytes[at] == STREAM_H264 && video < 0)
			video = (int)(be16(bytes + at + 1) & 0x1FFF);
		at += 5 + (be16(bytes + at + 3) & 0x0FFF);
	}
	if (video != demux->video_pid) {
		demux->video_pid = video;
		demux->whole_open = false;
		demux->unit_open = false;
	}
}

// What an access unit in Annex B starts with: whether it starts with a start code at all, and, of the NAL units
// up to its picture's first slice, whether the first is an access unit's delimiter, whether there is a sequence's
// parameter set and whether the picture is an IDR.
typedef struct {
	bool sound;
	bool delimited;
	bool sps;
	bool idr;
} Look;

static Look look(const uint8_t *bytes, size_t count)
{
	Look found = { false, false, false, false };
	size_t at = 0;
	while (at < count && bytes[at] == 0)
		at++;
	if (at < 2 || at >= count || bytes[at] != 1)
		return found;
	found.sound = true;
	found.delimited = at + 1 < count && (bytes[at + 1] & 0x1F) == NAL_AUD;
	// `at` is on a start code's 1, and the NAL unit's first byte, which says its kind, is the next.
	while (++at < count) {
		const uint32_t kind = bytes[at] & 0x1F;
		found.sps = found.sps || kind == NAL_SPS;
		found.idr = found.idr || kind == NAL_IDR;
		if (kind >= NAL_SLICE && kind <= NAL_IDR)
			break;
		while (at + 2 < count && !(bytes[at] == 0 && bytes[at + 1] == 0 && bytes[at + 2] == 1))
			at++;
		if (at + 2 >= count)
			break;
		at += 2;
	}
	return found;
}

// A time of the stream's clock, which goes round, as the time nearest the last one.
static int64_t unwrapped(const HlsDemux *demux, int64_t ticks)
{
	if (!demux->timed)
		return ticks;
	const int64_t round = (int64_t)1 << CLOCK_BITS;
	const int64_t ahead = demux->clock - ticks + round / 2;
	const int64_t rounds = ahead >= 0 ? ahead / round : -((round - 1 - ahead) / round);
	return ticks + rounds * round;
}

// Gives the access unit that has been put together of PES packets, if there is one.
static void ts_give(HlsDemux *demux, Giving *giving)
{
	const bool held = demux->whole_open;
	demux->whole_open = false;
	if (!held || giving->stopped)
		return;
	const Look found = look(demux->whole, demux->whole_count);
	give(giving, demux->whole, demux->whole_count, (double)demux->whole_clock / CLOCK_HZ,
		found.idr || (demux->whole_marked && found.sps));
}

// Ends the PES packet that has been put together: the start of an access unit, which ends the one before, or
// more of the one before. A packet that isn't whole is nobody's, and nothing after it is added to the unit it
// may have been part of.
static void ts_packet_end(HlsDemux *demux, Giving *giving)
{
	const bool opened = demux->unit_open;
	const size_t count = demux->unit_count;
	const uint8_t *const bytes = demux->unit;
	demux->unit_open = false;
	demux->unit_count = 0;
	if (!opened)
		return;
	const bool headed = !demux->unit_bad && count >= PES_HEADER && bytes[0] == 0 && bytes[1] == 0 &&
		bytes[2] == 1 && (bytes[6] & 0xC0) == 0x80;
	// A length of 0 is a packet that ends where the next starts; one that says its length and is shorter was
	// cut off.
	const size_t said = headed ? be16(bytes + 4) : 0;
	const size_t end = said != 0 ? 6 + said : count;
	const size_t from = headed ? PES_HEADER + (size_t)bytes[8] : 0;
	if (!headed || end > count || from >= end) {
		demux->whole_shut = true;
		return;
	}
	// The time it is shown at: 33 bits in five bytes, a marker bit after each part.
	const bool timed = (bytes[7] & 0x80) && bytes[8] >= 5;
	if (timed) {
		const int64_t ticks = (int64_t)(bytes[9] >> 1 & 7) << 30 | (int64_t)bytes[10] << 22 |
			(int64_t)(bytes[11] >> 1) << 15 | (int64_t)bytes[12] << 7 | (int64_t)(bytes[13] >> 1);
		demux->clock = unwrapped(demux, ticks);
		demux->timed = true;
	}
	const uint8_t *const data = bytes + from;
	const size_t size = end - from;
	const Look found = look(data, size);
	// More of the unit before: data that doesn't start as a NAL unit does, or, in a stream whose units start
	// with a delimiter, a packet of the unit's own time that starts with none.
	const bool same_time = timed && demux->whole_timed && demux->clock == demux->whole_clock;
	if (!found.sound || (demux->whole_open && demux->whole_delimited && !found.delimited && same_time)) {
		if (!demux->whole_open || demux->whole_shut)
			return;
		if (!fit(&demux->whole, &demux->whole_room, demux->whole_count + size)) {
			// Longer than any unit taken: none of it is given.
			demux->whole_open = false;
			return;
		}
		memcpy(demux->whole + demux->whole_count, data, size);
		demux->whole_count += size;
		return;
	}
	ts_give(demux, giving);
	demux->whole_shut = false;
	if (giving->stopped || !fit(&demux->whole, &demux->whole_room, size))
		return;
	memcpy(demux->whole, data, size);
	demux->whole_count = size;
	demux->whole_clock = demux->clock;
	demux->whole_timed = timed;
	demux->whole_marked = demux->unit_marked;
	demux->whole_delimited = found.delimited;
	demux->whole_open = true;
}

static bool is_ts(const uint8_t *segment, size_t count)
{
	return count >= TS_PACKET && segment[0] == TS_SYNC && (count < 2 * TS_PACKET || segment[TS_PACKET] == TS_SYNC) &&
		(count < 3 * TS_PACKET || segment[2 * TS_PACKET] == TS_SYNC);
}

static int ts_segment(HlsDemux *demux, const uint8_t *segment, size_t count, Giving *giving)
{
	// A segment's tables and units start afresh. Which packets hold what stays as the last segment had it, for
	// one that doesn't say before its video starts.
	demux->pat.count = 0;
	demux->pmt.count = 0;
	demux->unit_open = false;
	demux->unit_count = 0;
	demux->whole_open = false;
	demux->whole_count = 0;
	demux->whole_shut = false;
	size_t at = 0;
	bool in_step = true;
	while (count - at >= TS_PACKET && !giving->stopped) {
		const uint8_t *const packet = segment + at;
		// Out of step, the next packet is where two in a row start as packets do.
		if (packet[0] != TS_SYNC ||
			(!in_step && count - at >= 2 * TS_PACKET && packet[TS_PACKET] != TS_SYNC)) {
			in_step = false;
			demux->unit_open = false;
			demux->whole_shut = true;
			at++;
			continue;
		}
		in_step = true;
		at += TS_PACKET;
		// One its sender knows to be damaged, or scrambled, is passed over.
		if ((packet[1] & 0x80) || (packet[3] & 0xC0))
			continue;
		const bool starts = packet[1] & 0x40;
		const int pid = (packet[1] & 0x1F) << 8 | packet[2];
		// After the four bytes may come an adaptation field, whose second byte's flags say whether a decoder
		// can start here, and then what the packet holds, if anything.
		const uint32_t fields = packet[3] >> 4 & 3;
		size_t from = 4;
		bool marked = false;
		if (fields & 2) {
			const size_t length = packet[4];
			marked = length > 0 && (packet[5] & 0x40);
			from = 5 + length;
		}
		if (!(fields & 1) || from >= TS_PACKET)
			continue;
		const uint8_t *const payload = packet + from;
		const size_t size = TS_PACKET - from;
		if (pid == PID_PAT) {
			if (section_add(&demux->pat, payload, size, starts)) {
				read_pat(demux);
				demux->pat.count = 0;
			}
		} else if (pid == demux->pmt_pid) {
			if (section_add(&demux->pmt, payload, size, starts)) {
				read_pmt(demux);
				demux->pmt.count = 0;
			}
		} else if (pid == demux->video_pid) {
			// A packet that starts a PES packet ends the one before.
			if (starts) {
				ts_packet_end(demux, giving);
				demux->unit_open = true;
				demux->unit_marked = marked;
				demux->unit_bad = false;
			}
			if (demux->unit_open && !demux->unit_bad) {
				if (unit_fit(demux, demux->unit_count + size)) {
					memcpy(demux->unit + demux->unit_count, payload, size);
					demux->unit_count += size;
				} else {
					demux->unit_bad = true;
				}
			}
		}
	}
	// The last packet ends with the segment, and the last unit with it.
	if (!giving->stopped)
		ts_packet_end(demux, giving);
	ts_give(demux, giving);
	demux->unit_open = false;
	demux->unit_count = 0;
	demux->whole_count = 0;
	return demux->video_pid < 0 ? -1 : giving->given;
}

// ---- A fragmented MP4 ------------------------------------------------------------------------------------------

// A run of a file's bytes.
typedef struct {
	const uint8_t *at;
	size_t count;
} Bytes;

// A box's kind is four letters.
static uint32_t kind_of(const char *letters)
{
	return be32((const uint8_t *)letters);
}

// The next box of a run of boxes: its kind and what is inside it, the run then starting after it. False at the
// run's end, and for a box that says it is longer than what is left.
static bool next_box(Bytes *run, uint32_t *kind, Bytes *inside)
{
	if (run->count < 8)
		return false;
	uint64_t size = be32(run->at);
	size_t header = 8;
	*kind = be32(run->at + 4);
	if (size == 1) {
		// A length too great for 32 bits comes after the kind.
		if (run->count < 16)
			return false;
		size = be64(run->at + 8);
		header = 16;
	} else if (size == 0) {
		// To the end.
		size = run->count;
	}
	if (size < header || size > run->count)
		return false;
	inside->at = run->at + header;
	inside->count = (size_t)size - header;
	run->at += (size_t)size;
	run->count -= (size_t)size;
	return true;
}

// The first box of a kind in a run of boxes.
static bool find_box(Bytes run, const char *letters, Bytes *inside)
{
	const uint32_t wanted = kind_of(letters);
	uint32_t kind = 0;
	while (next_box(&run, &kind, inside)) {
		if (kind == wanted)
			return true;
	}
	return false;
}

// An avcC box: how many bytes say how long a NAL unit is, and the parameter sets, the sequence's and then the
// picture's, each with its length before it, which are kept with start codes before them.
static bool read_avcc(HlsDemux *demux, Bytes avcc)
{
	if (avcc.count < 6 || avcc.at[0] != 1)
		return false;
	uint8_t sets[SETS_MAX];
	size_t sets_count = 0;
	size_t at = 5;
	for (uint32_t pass = 0; pass < 2; pass++) {
		if (at >= avcc.count)
			return false;
		// The bits over a count are reserved, and some files leave them 0.
		uint32_t left = pass == 0 ? avcc.at[at] & 0x1Fu : avcc.at[at];
		at++;
		for (; left > 0; left--) {
			if (avcc.count - at < 2)
				return false;
			const size_t length = be16(avcc.at + at);
			at += 2;
			if (avcc.count - at < length || SETS_MAX - sets_count < sizeof START_CODE + length)
				return false;
			if (length > 0) {
				memcpy(sets + sets_count, START_CODE, sizeof START_CODE);
				memcpy(sets + sets_count + sizeof START_CODE, avcc.at + at, length);
				sets_count += sizeof START_CODE + length;
			}
			at += length;
		}
	}
	demux->length_bytes = (avcc.at[4] & 3u) + 1;
	memcpy(demux->sets, sets, sets_count);
	demux->sets_count = sets_count;
	return true;
}

// A track of an init file: if it is H.264 video, its number, its clock and its parameter sets are taken.
static bool read_track(HlsDemux *demux, Bytes trak)
{
	Bytes tkhd = { NULL, 0 };
	Bytes mdia = { NULL, 0 };
	Bytes mdhd = { NULL, 0 };
	Bytes hdlr = { NULL, 0 };
	Bytes minf = { NULL, 0 };
	Bytes stbl = { NULL, 0 };
	Bytes stsd = { NULL, 0 };
	if (!find_box(trak, "tkhd", &tkhd) || !find_box(trak, "mdia", &mdia) || !find_box(mdia, "mdhd", &mdhd) ||
		!find_box(mdia, "hdlr", &hdlr) || !find_box(mdia, "minf", &minf) || !find_box(minf, "stbl", &stbl) ||
		!find_box(stbl, "stsd", &stsd))
		return false;
	// What handles the track: video's is "vide".
	if (hdlr.count < 12 || be32(hdlr.at + 8) != kind_of("vide"))
		return false;
	// Both headers start with a version, whose second has its two times in 64 bits, before the number wanted.
	const size_t track_at = tkhd.count > 0 && tkhd.at[0] == 1 ? 20 : 12;
	const size_t scale_at = mdhd.count > 0 && mdhd.at[0] == 1 ? 20 : 12;
	if (tkhd.count < track_at + 4 || mdhd.count < scale_at + 4)
		return false;
	const uint32_t timescale = be32(mdhd.at + scale_at);
	if (timescale == 0)
		return false;
	// The descriptions of the track's samples, a box each after a count: H.264's is "avc1", or "avc3" for a
	// stream that carries its parameter sets itself.
	if (stsd.count < 8)
		return false;
	Bytes entries = { stsd.at + 8, stsd.count - 8 };
	uint32_t kind = 0;
	Bytes entry = { NULL, 0 };
	while (next_box(&entries, &kind, &entry)) {
		if ((kind != kind_of("avc1") && kind != kind_of("avc3")) || entry.count < VISUAL_ENTRY)
			continue;
		const Bytes inside = { entry.at + VISUAL_ENTRY, entry.count - VISUAL_ENTRY };
		Bytes avcc = { NULL, 0 };
		if (!find_box(inside, "avcC", &avcc) || !read_avcc(demux, avcc))
			continue;
		demux->track = be32(tkhd.at + track_at);
		demux->timescale = timescale;
		return true;
	}
	return false;
}

// An init file's movie box: its first track of H.264 video, and what its samples are taken to be.
static bool read_movie(HlsDemux *demux, Bytes moov)
{
	Bytes run = moov;
	uint32_t kind = 0;
	Bytes inside = { NULL, 0 };
	bool found = false;
	while (!found && next_box(&run, &kind, &inside)) {
		if (kind == kind_of("trak"))
			found = read_track(demux, inside);
	}
	if (!found)
		return false;
	demux->configured = true;
	demux->default_duration = 0;
	demux->default_size = 0;
	demux->next_time = 0;
	Bytes mvex = { NULL, 0 };
	if (find_box(moov, "mvex", &mvex)) {
		run = mvex;
		while (next_box(&run, &kind, &inside)) {
			// A version, the track, which description, then a sample's duration and its size.
			if (kind == kind_of("trex") && inside.count >= 20 && be32(inside.at + 4) == demux->track) {
				demux->default_duration = be32(inside.at + 12);
				demux->default_size = be32(inside.at + 16);
			}
		}
	}
	return true;
}

static uint32_t sample_nal_length(const HlsDemux *demux, const uint8_t *at)
{
	uint32_t length = 0;
	for (uint32_t i = 0; i < demux->length_bytes; i++)
		length = length << 8 | at[i];
	return length;
}

// Gives a sample as an access unit: a start code in place of each NAL unit's length, and before an IDR picture
// that comes without them the parameter sets of the init file, after the delimiter if the unit starts with one.
// A sample whose lengths don't add up to it isn't given.
static void give_sample(HlsDemux *demux, const uint8_t *sample, size_t count, double seconds, Giving *giving)
{
	const size_t prefix = demux->length_bytes;
	size_t out = 0;
	bool idr = false;
	bool sps = false;
	for (size_t at = 0; at < count;) {
		if (count - at < prefix)
			return;
		const size_t length = sample_nal_length(demux, sample + at);
		at += prefix;
		if (length > count - at || length > UNIT_MAX)
			return;
		if (length > 0) {
			const uint32_t kind = sample[at] & 0x1F;
			idr = idr || kind == NAL_IDR;
			sps = sps || kind == NAL_SPS;
			out += sizeof START_CODE + length;
		}
		// Past the most taken.
		if (out > UNIT_MAX)
			return;
		at += length;
	}
	bool sets_due = idr && !sps && demux->sets_count > 0;
	if (sets_due)
		out += demux->sets_count;
	if (out == 0 || !unit_fit(demux, out))
		return;
	uint8_t *to = demux->unit;
	for (size_t at = 0; at < count;) {
		const size_t length = sample_nal_length(demux, sample + at);
		at += prefix;
		if (length > 0) {
			if (sets_due && (sample[at] & 0x1F) != NAL_AUD) {
				memcpy(to, demux->sets, demux->sets_count);
				to += demux->sets_count;
				sets_due = false;
			}
			memcpy(to, START_CODE, sizeof START_CODE);
			memcpy(to + sizeof START_CODE, sample + at, length);
			to += sizeof START_CODE + length;
		}
		at += length;
	}
	give(giving, demux->unit, out, seconds, idr);
}

// A movie fragment, which starts `moof_at` bytes into the segment: each track's runs of samples say where in
// the segment their bytes are, and the video track's are given.
static void read_fragment(HlsDemux *demux, const uint8_t *segment, size_t count, size_t moof_at, Bytes moof,
	Giving *giving)
{
	Bytes trafs = moof;
	uint32_t kind = 0;
	Bytes traf = { NULL, 0 };
	bool first = true;
	// Where the track before left off, which is where the next one's bytes start if it says nothing else.
	uint64_t data_end = moof_at;
	while (!giving->stopped && next_box(&trafs, &kind, &traf)) {
		Bytes tfhd = { NULL, 0 };
		if (kind != kind_of("traf") || !find_box(traf, "tfhd", &tfhd) || tfhd.count < 8)
			continue;
		// The header: flags, the track, then the fields the flags say are there.
		const uint32_t flags = be32(tfhd.at) & 0xFFFFFFu;
		const bool ours = be32(tfhd.at + 4) == demux->track;
		uint64_t base = (flags & TFHD_BASE_IS_MOOF) || first ? moof_at : data_end;
		uint32_t duration = demux->default_duration;
		uint32_t size = demux->default_size;
		const size_t fields = ((flags & TFHD_BASE) ? 8 : 0) + ((flags & TFHD_DESCRIPTION) ? 4 : 0) +
			((flags & TFHD_DURATION) ? 4 : 0) + ((flags & TFHD_SIZE) ? 4 : 0);
		if (tfhd.count - 8 < fields)
			continue;
		first = false;
		size_t at = 8;
		if (flags & TFHD_BASE) {
			base = be64(tfhd.at + at);
			at += 8;
		}
		if (flags & TFHD_DESCRIPTION)
			at += 4;
		if (flags & TFHD_DURATION) {
			duration = be32(tfhd.at + at);
			at += 4;
		}
		if (flags & TFHD_SIZE)
			size = be32(tfhd.at + at);
		// When the fragment's first sample is decoded, in the track's clock.
		uint64_t time = demux->next_time;
		Bytes tfdt = { NULL, 0 };
		if (find_box(traf, "tfdt", &tfdt)) {
			if (tfdt.count >= 12 && tfdt.at[0] == 1)
				time = be64(tfdt.at + 4);
			else if (tfdt.count >= 8 && tfdt.at[0] == 0)
				time = be32(tfdt.at + 4);
		}
		Bytes runs = traf;
		Bytes trun = { NULL, 0 };
		uint64_t data_at = base;
		while (!giving->stopped && next_box(&runs, &kind, &trun)) {
			if (kind != kind_of("trun"))
				continue;
			if (trun.count < 8)
				break;
			// A run: flags, how many samples, where its bytes start from the base, and then for each sample
			// the fields the flags say are there.
			const uint32_t run_flags = be32(trun.at) & 0xFFFFFFu;
			const bool shifts_signed = trun.at[0] != 0;
			const uint32_t samples = be32(trun.at + 4);
			const size_t head = 8 + ((run_flags & TRUN_OFFSET) ? 4 : 0) + ((run_flags & TRUN_FIRST_FLAGS) ? 4 : 0);
			const size_t each = ((run_flags & TRUN_DURATION) ? 4 : 0) + ((run_flags & TRUN_SIZE) ? 4 : 0) +
				((run_flags & TRUN_FLAGS) ? 4 : 0) + ((run_flags & TRUN_SHIFT) ? 4 : 0);
			if (trun.count < head || samples > RUN_SAMPLES_MAX || (uint64_t)samples * each > trun.count - head)
				break;
			if (run_flags & TRUN_OFFSET)
				data_at = base + (uint64_t)(int64_t)(int32_t)be32(trun.at + 8);
			const uint8_t *field = trun.at + head;
			for (uint32_t i = 0; i < samples && !giving->stopped && data_at <= count; i++) {
				uint32_t sample_duration = duration;
				uint32_t sample_size = size;
				int64_t shift = 0;
				if (run_flags & TRUN_DURATION) {
					sample_duration = be32(field);
					field += 4;
				}
				if (run_flags & TRUN_SIZE) {
					sample_size = be32(field);
					field += 4;
				}
				if (run_flags & TRUN_FLAGS)
					field += 4;
				// How long after it is decoded a sample is shown.
				if (run_flags & TRUN_SHIFT) {
					shift = shifts_signed ? (int64_t)(int32_t)be32(field) : (int64_t)be32(field);
					field += 4;
				}
				if (ours && sample_size > 0 && sample_size <= count - data_at)
					give_sample(demux, segment + (size_t)data_at, sample_size,
						((double)time + (double)shift) / (double)demux->timescale, giving);
				data_at += sample_size;
				time += sample_duration;
			}
		}
		data_end = data_at;
		if (ours)
			demux->next_time = time;
	}
}

static bool is_mp4(const uint8_t *segment, size_t count)
{
	static const char KINDS[][5] = { "styp", "moof", "sidx", "ftyp", "moov", "mdat", "emsg", "prft", "free", "skip" };
	if (count < 8)
		return false;
	for (size_t i = 0; i < sizeof KINDS / sizeof KINDS[0]; i++) {
		if (memcmp(segment + 4, KINDS[i], 4) == 0)
			return true;
	}
	return false;
}

static int mp4_segment(HlsDemux *demux, const uint8_t *segment, size_t count, Giving *giving)
{
	Bytes run = { segment, count };
	bool fragments = false;
	while (!giving->stopped) {
		const size_t at = (size_t)(run.at - segment);
		uint32_t kind = 0;
		Bytes inside = { NULL, 0 };
		if (!next_box(&run, &kind, &inside))
			break;
		if (kind == kind_of("moov")) {
			// A segment that brings its own init file.
			(void)read_movie(demux, inside);
		} else if (kind == kind_of("moof")) {
			fragments = true;
			if (demux->configured)
				read_fragment(demux, segment, count, at, inside, giving);
		}
	}
	return demux->configured && fragments ? giving->given : -1;
}

// ---- What the app calls ----------------------------------------------------------------------------------------

HlsDemux *hls_demux_open(void)
{
	HlsDemux *const demux = calloc(1, sizeof *demux);
	if (!demux)
		return NULL;
	demux->pmt_pid = -1;
	demux->video_pid = -1;
	return demux;
}

void hls_demux_close(HlsDemux *demux)
{
	if (!demux)
		return;
	free(demux->unit);
	free(demux->whole);
	free(demux);
}

bool hls_demux_init(HlsDemux *demux, const uint8_t *init, size_t count)
{
	if (!demux || !init)
		return false;
	Bytes moov = { NULL, 0 };
	return find_box((Bytes){ init, count }, "moov", &moov) && read_movie(demux, moov);
}

int hls_demux_segment(HlsDemux *demux, const uint8_t *segment, size_t count,
	bool (*unit)(void *context, const HlsUnit *unit), void *context)
{
	if (!demux || !segment || !unit)
		return -1;
	Giving giving = { .unit = unit, .context = context };
	if (is_ts(segment, count))
		return ts_segment(demux, segment, count, &giving);
	if (is_mp4(segment, count))
		return mp4_segment(demux, segment, count, &giving);
	return -1;
}
