// A gzip file held in memory (RFC 1952), unpacked with stb's inflate: what a server sends when it is told the answer
// may come packed.

#ifndef APP_GZIP_H
#define APP_GZIP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Whether the bytes start as a gzip file does.
bool gzip_is(const uint8_t *bytes, size_t size_bytes);
// The file's contents, from malloc, the caller's to free. False if it isn't a gzip file, is cut short, or unpacks to
// another size than its last bytes say.
bool gzip_unpack(const uint8_t *packed, size_t packed_bytes, uint8_t **bytes, size_t *size_bytes);

#endif
