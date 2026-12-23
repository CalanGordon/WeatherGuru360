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
// Makes the picture no longer than `most` a side, halving it while it is, and its sides multiples of 4, as DXT1
// takes them, by showing a pixel or two of a side twice. False without memory, the picture then as far as it got.
bool image_fit_blocks(Image *image, uint32_t most);
// The picture as DXT1, an eighth of its size: for each 4 by 4 pixels, a row of them after another from the top,
// four 16-bit words as the CPU holds them. The first two are colours, 5 bits of red over 6 of green over 5 of
// blue, and the other two say of each pixel, two bits each from the block's top left, which of four colours it
// is: the first, the second, or one of the two between them. The picture's sides are multiples of 4, and `words`
// has room for width * height / 4.
void image_to_dxt1(const Image *image, uint16_t *words);
// How many levels a picture packed so is given, itself counted: 3, the picture and two halvings of it, where
// both its sides are powers of two and the lesser is IMAGE_LEVELS_FROM or more; else 1. The GPU keeps every
// level in whole tiles of 128 texels a side, so a smaller picture's halvings would take more room than it
// does, and reads a level by halving a side that is a power of two.
enum { IMAGE_LEVELS = 3, IMAGE_LEVELS_FROM = 256 };
uint32_t image_dxt1_levels(uint32_t width, uint32_t height);
// The words that many levels of a picture take, one level after another.
size_t image_dxt1_words(uint32_t width, uint32_t height, uint32_t levels);
// The picture and its halvings as DXT1, the picture first, in image_dxt1_words words. A level seen from
// further off than it is sharp is what keeps a picture from glittering there. False without memory.
bool image_to_dxt1_levels(const Image *image, uint32_t levels, uint16_t *words);
// A pixel of a DXT1 block as the GPU shows it, 0x00RRGGBB.
uint32_t image_dxt1_pixel(const uint16_t block[4], uint32_t x, uint32_t y);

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
