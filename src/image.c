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
