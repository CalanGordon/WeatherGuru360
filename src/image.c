#include "image.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "app_log.h"
#include "stb_image.h"
#include "vecmath.h"

bool image_decode(Image *image, const void *bytes, size_t size_bytes, const char *name)
{
	memset(image, 0, sizeof *image);
	int width = 0;
	int height = 0;
	int channels = 0;
	// Four bytes a pixel: red, green, blue, alpha.
	unsigned char *const rgba = stbi_load_from_memory(bytes, (int)size_bytes, &width, &height, &channels, 4);
	if (!rgba) {
		app_log("image: %s didn't decode: %s", name, stbi_failure_reason());
		return false;
	}
	// In place: stb's buffer is from malloc, so it's aligned for words, and each pixel is read before it's written.
	uint32_t *const argb = (uint32_t *)(void *)rgba;
	const size_t pixels = (size_t)width * (size_t)height;
	for (size_t i = 0; i < pixels; i++) {
		const unsigned char *const p = rgba + i * 4;
		const uint32_t word = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
		memcpy(&argb[i], &word, sizeof word);
	}
	image->width = (uint32_t)width;
	image->height = (uint32_t)height;
	image->argb = argb;
	return true;
}

bool image_halve(Image *half, const Image *image)
{
	half->width = image->width > 1 ? image->width / 2 : 1;
	half->height = image->height > 1 ? image->height / 2 : 1;
	half->argb = malloc((size_t)half->width * half->height * sizeof half->argb[0]);
	if (!half->argb)
		return false;
	// A side already 1 pixel long is read twice, which averages it with itself.
	const uint32_t step_x = image->width > 1 ? 1 : 0;
	const uint32_t step_y = image->height > 1 ? 1 : 0;
	for (uint32_t y = 0; y < half->height; y++) {
		const uint32_t *const top = image->argb + (size_t)(y * 2) * image->width;
		const uint32_t *const bottom = top + (size_t)step_y * image->width;
		uint32_t *const out = half->argb + (size_t)y * half->width;
		for (uint32_t x = 0; x < half->width; x++) {
			const uint32_t a = top[x * 2];
			const uint32_t b = top[x * 2 + step_x];
			const uint32_t c = bottom[x * 2];
			const uint32_t d = bottom[x * 2 + step_x];
			uint32_t word = 0;
			for (uint32_t shift = 0; shift < 32; shift += 8) {
				const uint32_t sum = (a >> shift & 0xFF) + (b >> shift & 0xFF) + (c >> shift & 0xFF) + (d >> shift & 0xFF);
				word |= (sum + 2) / 4 << shift;
			}
			out[x] = word;
		}
	}
	return true;
}

uint32_t image_at(const Image *image, float lat, float lon)
{
	float u = (lon + APP_PI) / (2.0f * APP_PI);
	u -= floorf(u);
	float v = (APP_PI / 2.0f - lat) / APP_PI;
	v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
	// The pixel whose centre is up and left of the point, then it, the one to its right and the two below.
	const float fx = u * (float)image->width - 0.5f;
	const float fy = v * (float)image->height - 0.5f;
	const int32_t x0 = (int32_t)floorf(fx);
	const int32_t y0 = (int32_t)floorf(fy);
	uint32_t sums[3] = { 0, 0, 0 };
	for (int32_t dy = 0; dy < 2; dy++) {
		for (int32_t dx = 0; dx < 2; dx++) {
			// Longitude wraps; latitude stops at the poles.
			const uint32_t x = (uint32_t)(x0 + dx + (int32_t)image->width) % image->width;
			int32_t y = y0 + dy;
			y = y < 0 ? 0 : y >= (int32_t)image->height ? (int32_t)image->height - 1 : y;
			const uint32_t pixel = image->argb[(size_t)y * image->width + x];
			sums[0] += pixel >> 16 & 0xFF;
			sums[1] += pixel >> 8 & 0xFF;
			sums[2] += pixel & 0xFF;
		}
	}
	return (sums[0] + 2) / 4 << 16 | (sums[1] + 2) / 4 << 8 | (sums[2] + 2) / 4;
}

void image_free(Image *image)
{
	free(image->argb);
	memset(image, 0, sizeof *image);
}

bool gray_decode(Gray *gray, const void *bytes, size_t size_bytes, const char *name)
{
	memset(gray, 0, sizeof *gray);
	int width = 0;
	int height = 0;
	int channels = 0;
	unsigned char *const pixels = stbi_load_from_memory(bytes, (int)size_bytes, &width, &height, &channels, 1);
	if (!pixels) {
		app_log("image: %s didn't decode: %s", name, stbi_failure_reason());
		return false;
	}
	gray->width = (uint32_t)width;
	gray->height = (uint32_t)height;
	gray->pixels = pixels;
	return true;
}

bool gray_halve(Gray *half, const Gray *gray)
{
	half->width = gray->width > 1 ? gray->width / 2 : 1;
	half->height = gray->height > 1 ? gray->height / 2 : 1;
	half->pixels = malloc((size_t)half->width * half->height);
	if (!half->pixels)
		return false;
	const uint32_t step_x = gray->width > 1 ? 1 : 0;
	const uint32_t step_y = gray->height > 1 ? 1 : 0;
	for (uint32_t y = 0; y < half->height; y++) {
		const uint8_t *const top = gray->pixels + (size_t)(y * 2) * gray->width;
		const uint8_t *const bottom = top + (size_t)step_y * gray->width;
		uint8_t *const out = half->pixels + (size_t)y * half->width;
		for (uint32_t x = 0; x < half->width; x++)
			out[x] = (uint8_t)((top[x * 2] + top[x * 2 + step_x] + bottom[x * 2] + bottom[x * 2 + step_x] + 2) / 4);
	}
	return true;
}

void gray_free(Gray *gray)
{
	free(gray->pixels);
	memset(gray, 0, sizeof *gray);
}

bool gray_drop_near_white(Gray *gray, uint32_t first_row, uint32_t rows, uint8_t white, uint32_t reach)
{
	const uint32_t width = gray->width;
	if (first_row + rows > gray->height || rows == 0)
		return false;
	uint8_t *const is_white = malloc((size_t)width * rows);
	uint8_t *const across = malloc((size_t)width * rows);
	const bool got = is_white && across;
	if (got) {
		uint8_t *const pixels = gray->pixels + (size_t)first_row * width;
		for (size_t i = 0; i < (size_t)width * rows; i++)
			is_white[i] = pixels[i] >= white;
		// Spread across, round the Earth, then down.
		for (uint32_t y = 0; y < rows; y++) {
			const uint8_t *const row = is_white + (size_t)y * width;
			for (uint32_t x = 0; x < width; x++) {
				uint8_t any = 0;
				for (uint32_t step = 0; step <= 2 * reach; step++)
					any |= row[(x + width * (reach / width + 1) - reach + step) % width];
				across[(size_t)y * width + x] = any;
			}
		}
		for (uint32_t y = 0; y < rows; y++) {
			const uint32_t from = y >= reach ? y - reach : 0;
			const uint32_t to = y + reach < rows ? y + reach : rows - 1;
			for (uint32_t x = 0; x < width; x++) {
				uint8_t any = 0;
				for (uint32_t row = from; row <= to; row++)
					any |= across[(size_t)row * width + x];
				if (any)
					pixels[(size_t)y * width + x] = 0;
			}
		}
	}
	free(across);
	free(is_white);
	return got;
}

bool image_fit_blocks(Image *image, uint32_t most)
{
	while (image->width > most || image->height > most) {
		Image half;
		if (!image_halve(&half, image))
			return false;
		free(image->argb);
		*image = half;
	}
	const uint32_t width = (image->width + 3) / 4 * 4;
	const uint32_t height = (image->height + 3) / 4 * 4;
	if (width == image->width && height == image->height)
		return true;
	uint32_t *const argb = malloc((size_t)width * height * sizeof argb[0]);
	if (!argb)
		return false;
	// The pixel or two a side lacks comes of showing some of its pixels twice.
	for (uint32_t y = 0; y < height; y++) {
		const uint32_t *const row = image->argb + (size_t)(y * image->height / height) * image->width;
		for (uint32_t x = 0; x < width; x++)
			argb[(size_t)y * width + x] = row[x * image->width / width];
	}
	free(image->argb);
	image->argb = argb;
	image->width = width;
	image->height = height;
	return true;
}

// A colour of 8 bits a part as DXT1's 16: 5 of red, 6 of green, 5 of blue.
static uint16_t to_565(const int32_t rgb[3])
{
	return (uint16_t)((rgb[0] >> 3) << 11 | (rgb[1] >> 2) << 5 | rgb[2] >> 3);
}

// And back, each part's top bits again below them, as the GPU widens them.
static void from_565(uint16_t colour, int32_t rgb[3])
{
	const int32_t red = colour >> 11;
	const int32_t green = colour >> 5 & 0x3F;
	const int32_t blue = colour & 0x1F;
	rgb[0] = red << 3 | red >> 2;
	rgb[1] = green << 2 | green >> 4;
	rgb[2] = blue << 3 | blue >> 2;
}

// A block's four colours: its two, then the two between them, a third and two thirds of the way from the first, as
// they are when the first is the greater number; else the one halfway, and black.
static void block_colours(uint16_t first, uint16_t second, int32_t colours[4][3])
{
	from_565(first, colours[0]);
	from_565(second, colours[1]);
	for (uint32_t k = 0; k < 3; k++) {
		if (first > second) {
			colours[2][k] = (2 * colours[0][k] + colours[1][k] + 1) / 3;
			colours[3][k] = (colours[0][k] + 2 * colours[1][k] + 1) / 3;
		} else {
			colours[2][k] = (colours[0][k] + colours[1][k]) / 2;
			colours[3][k] = 0;
		}
	}
}

void image_to_dxt1(const Image *image, uint16_t *words)
{
	for (uint32_t by = 0; by < image->height / 4; by++) {
		for (uint32_t bx = 0; bx < image->width / 4; bx++) {
			// The block's two colours are the corners of the box its pixels' colours lie in, each drawn in a
			// little, as most of a photograph's blocks run from a dark colour to a light one.
			int32_t pixels[16][3];
			int32_t low[3] = { 255, 255, 255 };
			int32_t high[3] = { 0, 0, 0 };
			for (uint32_t i = 0; i < 16; i++) {
				const uint32_t pixel = image->argb[(size_t)(by * 4 + i / 4) * image->width + bx * 4 + i % 4];
				for (uint32_t k = 0; k < 3; k++) {
					const int32_t part = (int32_t)(pixel >> (16 - 8 * k) & 0xFF);
					pixels[i][k] = part;
					low[k] = part < low[k] ? part : low[k];
					high[k] = part > high[k] ? part : high[k];
				}
			}
			for (uint32_t k = 0; k < 3; k++) {
				const int32_t inset = (high[k] - low[k]) / 16;
				low[k] += inset;
				high[k] -= inset;
			}
			// Where red or green falls as blue rises, the box's other diagonal is the one the colours lie along.
			int32_t with_blue[2] = { 0, 0 };
			for (uint32_t i = 0; i < 16; i++) {
				const int32_t blue = 2 * pixels[i][2] - low[2] - high[2];
				with_blue[0] += (2 * pixels[i][0] - low[0] - high[0]) * blue;
				with_blue[1] += (2 * pixels[i][1] - low[1] - high[1]) * blue;
			}
			for (uint32_t k = 0; k < 2; k++) {
				if (with_blue[k] < 0) {
					const int32_t kept = low[k];
					low[k] = high[k];
					high[k] = kept;
				}
			}
			// The first colour is the greater number: the other way round, a block's fourth colour is see-through
			// black.
			const uint16_t one = to_565(high);
			const uint16_t other = to_565(low);
			const uint16_t first = one > other ? one : other;
			const uint16_t second = one > other ? other : one;
			uint32_t which = 0;
			if (first > second) {
				int32_t colours[4][3];
				block_colours(first, second, colours);
				for (uint32_t i = 0; i < 16; i++) {
					uint32_t best = 0;
					int32_t least = INT32_MAX;
					for (uint32_t c = 0; c < 4; c++) {
						int32_t off = 0;
						for (uint32_t k = 0; k < 3; k++)
							off += (pixels[i][k] - colours[c][k]) * (pixels[i][k] - colours[c][k]);
						if (off < least) {
							least = off;
							best = c;
						}
					}
					which |= best << (2 * i);
				}
			}
			uint16_t *const block = words + ((size_t)by * (image->width / 4) + bx) * 4;
			block[0] = first;
			block[1] = second;
			block[2] = (uint16_t)which;
			block[3] = (uint16_t)(which >> 16);
		}
	}
}

uint32_t image_dxt1_levels(uint32_t width, uint32_t height)
{
	const uint32_t least = width < height ? width : height;
	const bool powers = width && height && !(width & (width - 1)) && !(height & (height - 1));
	return powers && least >= IMAGE_LEVELS_FROM ? IMAGE_LEVELS : 1;
}

size_t image_dxt1_words(uint32_t width, uint32_t height, uint32_t levels)
{
	size_t words = 0;
	for (uint32_t level = 0; level < levels; level++)
		words += (size_t)(width >> level) * (height >> level) / 4;
	return words;
}

bool image_to_dxt1_levels(const Image *image, uint32_t levels, uint16_t *words)
{
	image_to_dxt1(image, words);
	Image from = *image;
	bool whole = true;
	for (uint32_t level = 1; level < levels && whole; level++) {
		words += (size_t)from.width * from.height / 4;
		Image half;
		whole = image_halve(&half, &from);
		if (whole)
			image_to_dxt1(&half, words);
		// The picture itself is the caller's; a halving is this function's own.
		if (level > 1)
			free(from.argb);
		from = whole ? half : (Image){ 0 };
	}
	if (levels > 1)
		free(from.argb);
	return whole;
}

uint32_t image_dxt1_pixel(const uint16_t block[4], uint32_t x, uint32_t y)
{
	int32_t colours[4][3];
	block_colours(block[0], block[1], colours);
	const uint32_t which = ((uint32_t)block[3] << 16 | block[2]) >> (2 * (y * 4 + x)) & 3;
	return (uint32_t)colours[which][0] << 16 | (uint32_t)colours[which][1] << 8 | (uint32_t)colours[which][2];
}
