#include "gzip.h"

#include <stdlib.h>

#include "stb_image.h"

enum {
	HEADER_BYTES = 10,
	// A CRC-32 of the contents, then their size, low byte first.
	TRAILER_BYTES = 8,
	METHOD_DEFLATE = 8,
	FLAG_HEADER_CRC = 2,
	FLAG_EXTRA = 4,
	FLAG_NAME = 8,
	FLAG_COMMENT = 16,
	UNPACKED_MAX_BYTES = 64 * 1024 * 1024,
};

bool gzip_is(const uint8_t *bytes, size_t size_bytes)
{
	return size_bytes >= 2 && bytes[0] == 0x1F && bytes[1] == 0x8B;
}

// Past a string that ends with a zero byte, or past the end if it has none.
static size_t past_string(const uint8_t *bytes, size_t size_bytes, size_t at)
{
	while (at < size_bytes && bytes[at])
		at++;
	return at + 1;
}

bool gzip_unpack(const uint8_t *packed, size_t packed_bytes, uint8_t **bytes, size_t *size_bytes)
{
	*bytes = NULL;
	*size_bytes = 0;
	if (!gzip_is(packed, packed_bytes) || packed_bytes < HEADER_BYTES + TRAILER_BYTES || packed[2] != METHOD_DEFLATE)
		return false;
	// After the fixed header come the parts its flags name, in this order.
	const uint8_t flags = packed[3];
	size_t at = HEADER_BYTES;
	if (flags & FLAG_EXTRA) {
		if (at + 2 > packed_bytes)
			return false;
		at += 2 + ((size_t)packed[at] | (size_t)packed[at + 1] << 8);
	}
	if (flags & FLAG_NAME)
		at = past_string(packed, packed_bytes, at);
	if (flags & FLAG_COMMENT)
		at = past_string(packed, packed_bytes, at);
	if (flags & FLAG_HEADER_CRC)
		at += 2;
	if (at + TRAILER_BYTES > packed_bytes)
		return false;
	const uint8_t *const size_at = packed + packed_bytes - 4;
	const uint32_t wanted =
		(uint32_t)size_at[0] | (uint32_t)size_at[1] << 8 | (uint32_t)size_at[2] << 16 | (uint32_t)size_at[3] << 24;
	if (wanted == 0 || wanted > UNPACKED_MAX_BYTES)
		return false;
	// The deflate stream alone, with no zlib header: stb grows its buffer if the size given is too small.
	int unpacked = 0;
	char *const contents = stbi_zlib_decode_malloc_guesssize_headerflag(
		(const char *)packed + at, (int)(packed_bytes - at - TRAILER_BYTES), (int)wanted, &unpacked, 0);
	if (!contents)
		return false;
	if (unpacked < 0 || (uint32_t)unpacked != wanted) {
		free(contents);
		return false;
	}
	*bytes = (uint8_t *)contents;
	*size_bytes = wanted;
	return true;
}
