// Pictures in memory: decoded from JPEG or PNG, halved for mip levels, and looked up by latitude and longitude.

#ifndef APP_IMAGE_H
#define APP_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// width by height pixels, a row after another from the top, each 0xAARRGGBB as the CPU holds a word, from malloc.
typedef struct {
	uint32_t width;
	uint32_t height;
	uint32_t *argb;
} Image;

// Decodes a JPEG or PNG file held in memory; false, with the reason logged under `name`, if it can't.
bool image_decode(Image *image, const void *bytes, size_t size_bytes, const char *name);
// A picture half the size each way, at least 1, each pixel the average of the four it covers; false without memory.
bool image_halve(Image *half, const Image *image);
// The picture's colour at a latitude and longitude, radians, as 0x00RRGGBB, for a map of the whole Earth, longitude
// 180 west at its left edge and the north pole at its top; the average of the four pixels around the point.
uint32_t image_at(const Image *image, float lat, float lon);
void image_free(Image *image);

// width by height pixels of one byte each, a row after another from the top, from malloc: 0 black to 255 white.
typedef struct {
	uint32_t width;
	uint32_t height;
	uint8_t *pixels;
} Gray;

// Decodes a JPEG or PNG file held in memory to grey; false, with the reason logged under `name`, if it can't.
bool gray_decode(Gray *gray, const void *bytes, size_t size_bytes, const char *name);
// A picture half the size each way, at least 1, each pixel the average of the four it covers; false without memory.
bool gray_halve(Gray *half, const Gray *gray);
// Zeroes, in rows first_row to first_row + rows - 1, every pixel within `reach` pixels, across or down, of one at
// least `white`; across wraps round the picture. False, the picture as it was, without memory.
bool gray_drop_near_white(Gray *gray, uint32_t first_row, uint32_t rows, uint8_t white, uint32_t reach);
void gray_free(Gray *gray);

#endif
