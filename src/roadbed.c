#include "roadbed.h"

#include <math.h>
#include <string.h>

enum {
	CELLS = ROADBED_CELLS,
	// The steps of the road, after the skin's heights: the least within a few cells, the greatest of those, and
	// the evening out.
	STEP_LEAST,
	STEP_GREATEST,
	STEP_EVEN,
	STEP_DONE,
};

// Cells whose heights differ by less than this are of one surface, and are evened out together, metres.
static const float EVEN_WITHIN_M = 0.45f;
static const float FAR_M = 1e9f;

void roadbed_clear(Roadbed *bed)
{
	bed->ready = false;
	bed->making = false;
	bed->used = 0;
	bed->rows_made = 0;
	bed->step = 0;
	bed->made = 0;
	bed->known = 0;
}

void roadbed_begin(Roadbed *bed, const double towards[3], double radius_m)
{
	RoadbedMap *const map = &bed->maps[bed->ready ? 1 - bed->used : bed->used];
	memcpy(map->centre, towards, sizeof map->centre);
	map->radius_m = radius_m;
	// East is across the pole's axis and the way up, north across those two: as the camera has them.
	const double level = sqrt(towards[0] * towards[0] + towards[2] * towards[2]);
	map->east[0] = level > 1e-9 ? towards[2] / level : 1.0;
	map->east[1] = 0.0;
	map->east[2] = level > 1e-9 ? -towards[0] / level : 0.0;
	map->north[0] = towards[1] * map->east[2] - towards[2] * map->east[1];
	map->north[1] = towards[2] * map->east[0] - towards[0] * map->east[2];
	map->north[2] = towards[0] * map->east[1] - towards[1] * map->east[0];
	bed->making = true;
	bed->rows_made = 0;
	bed->step = STEP_LEAST;
}

bool roadbed_making(const Roadbed *bed, double towards[3])
{
	if (!bed->making)
		return false;
	memcpy(towards, bed->maps[bed->ready ? 1 - bed->used : bed->used].centre, 3 * sizeof towards[0]);
	return true;
}

// The least or the greatest of each cell and those within a few cells of it along a row, then along a column, from
// one array into another by way of the scratch. A cell with no height counts for nothing, and stays without.
static void spread(Roadbed *bed, const float *from, float *to, bool greatest)
{
	for (uint32_t pass = 0; pass < 2; pass++) {
		const float *const in = pass == 0 ? from : bed->scratch;
		float *const out = pass == 0 ? bed->scratch : to;
		const int32_t stride = pass == 0 ? 1 : CELLS;
		for (int32_t y = 0; y < CELLS; y++) {
			for (int32_t x = 0; x < CELLS; x++) {
				const int32_t at = y * CELLS + x;
				if (in[at] == ROADBED_NONE) {
					out[at] = ROADBED_NONE;
					continue;
				}
				const int32_t along = pass == 0 ? x : y;
				float value = in[at];
				for (int32_t k = -ROADBED_OPEN_CELLS; k <= ROADBED_OPEN_CELLS; k++) {
					if (k == 0 || along + k < 0 || along + k >= CELLS)
						continue;
					const float other = in[at + k * stride];
					if (other == ROADBED_NONE)
						continue;
					value = greatest ? fmaxf(value, other) : fminf(value, other);
				}
				out[at] = value;
			}
		}
	}
}

bool roadbed_work(Roadbed *bed, uint32_t rows, RoadbedTop top, void *context)
{
	if (!bed->making)
		return false;
	RoadbedMap *const map = &bed->maps[bed->ready ? 1 - bed->used : bed->used];
	if (bed->rows_made < CELLS) {
		for (uint32_t done = 0; done < rows && bed->rows_made < CELLS; done++, bed->rows_made++) {
			const uint32_t y = bed->rows_made;
			const double north = ((double)y + 0.5 - CELLS / 2.0) * ROADBED_CELL_M / map->radius_m;
			for (uint32_t x = 0; x < CELLS; x++) {
				const double east = ((double)x + 0.5 - CELLS / 2.0) * ROADBED_CELL_M / map->radius_m;
				double towards[3];
				double length = 0.0;
				for (uint32_t k = 0; k < 3; k++) {
					towards[k] = map->centre[k] + map->east[k] * east + map->north[k] * north;
					length += towards[k] * towards[k];
				}
				length = sqrt(length);
				for (uint32_t k = 0; k < 3; k++)
					towards[k] /= length;
				float metres = 0.0f;
				map->top[y * CELLS + x] = top(context, towards, &metres) ? metres : ROADBED_NONE;
			}
		}
		return false;
	}
	switch (bed->step) {
	case STEP_LEAST:
		spread(bed, map->top, map->road, false);
		bed->step = STEP_GREATEST;
		return false;
	case STEP_GREATEST:
		// From the road into the road: the first pass reads all of it into the scratch before the second writes.
		spread(bed, map->road, map->road, true);
		bed->step = STEP_EVEN;
		return false;
	default:
		break;
	}
	// The road is never over the skin; and each cell is evened out with its neighbours of the same surface, as a
	// photographed road is rough by a hand's width.
	bed->known = 0;
	for (uint32_t i = 0; i < CELLS * CELLS; i++) {
		if (map->top[i] != ROADBED_NONE && map->road[i] != ROADBED_NONE) {
			map->road[i] = fminf(map->road[i], map->top[i]);
			bed->known++;
		} else {
			map->road[i] = ROADBED_NONE;
		}
		bed->scratch[i] = map->road[i];
	}
	for (int32_t y = 0; y < CELLS; y++) {
		for (int32_t x = 0; x < CELLS; x++) {
			const float here = bed->scratch[y * CELLS + x];
			if (here == ROADBED_NONE)
				continue;
			float sum = 0.0f;
			float count = 0.0f;
			for (int32_t dy = -1; dy <= 1; dy++) {
				for (int32_t dx = -1; dx <= 1; dx++) {
					if (x + dx < 0 || x + dx >= CELLS || y + dy < 0 || y + dy >= CELLS)
						continue;
					const float other = bed->scratch[(y + dy) * CELLS + x + dx];
					if (other == ROADBED_NONE || fabsf(other - here) > EVEN_WITHIN_M)
						continue;
					sum += other;
					count += 1.0f;
				}
			}
			map->road[y * CELLS + x] = sum / count;
		}
	}
	bed->step = STEP_DONE;
	bed->making = false;
	bed->used = (uint32_t)(map - bed->maps);
	bed->ready = true;
	bed->made++;
	return true;
}

void roadbed_make(Roadbed *bed, const double towards[3], double radius_m, RoadbedTop top, void *context)
{
	roadbed_begin(bed, towards, radius_m);
	// The rows, then the steps of the road: a few more turns than there are, in case.
	for (uint32_t turn = 0; turn < 8 && bed->making; turn++)
		(void)roadbed_work(bed, CELLS, top, context);
}

// Where a place is on a map: east and north of its middle, metres.
static void place_on(const RoadbedMap *map, const double towards[3], float *east, float *north)
{
	*east = (float)((towards[0] * map->east[0] + towards[1] * map->east[1] + towards[2] * map->east[2]) *
		map->radius_m);
	*north = (float)((towards[0] * map->north[0] + towards[1] * map->north[1] + towards[2] * map->north[2]) *
		map->radius_m);
}

float roadbed_away(const Roadbed *bed, const double towards[3])
{
	if (!bed->ready)
		return FAR_M;
	const RoadbedMap *const map = &bed->maps[bed->used];
	// The other side of the Earth has the same east and north of the middle.
	if (towards[0] * map->centre[0] + towards[1] * map->centre[1] + towards[2] * map->centre[2] < 0.5)
		return FAR_M;
	float east = 0.0f;
	float north = 0.0f;
	place_on(map, towards, &east, &north);
	return sqrtf(east * east + north * north);
}

static bool height_at(const Roadbed *bed, const float *cells, const double towards[3], float *metres)
{
	if (!bed->ready)
		return false;
	const RoadbedMap *const map = &bed->maps[bed->used];
	if (towards[0] * map->centre[0] + towards[1] * map->centre[1] + towards[2] * map->centre[2] < 0.5)
		return false;
	float east = 0.0f;
	float north = 0.0f;
	place_on(map, towards, &east, &north);
	// In cells, from the first cell's middle.
	const float x = east / (float)ROADBED_CELL_M + (float)CELLS / 2.0f - 0.5f;
	const float y = north / (float)ROADBED_CELL_M + (float)CELLS / 2.0f - 0.5f;
	if (x < 0.0f || y < 0.0f || x > (float)(CELLS - 1) || y > (float)(CELLS - 1))
		return false;
	const uint32_t left = (uint32_t)x;
	const uint32_t top = (uint32_t)y;
	const uint32_t right = left + 1 < CELLS ? left + 1 : left;
	const uint32_t bottom = top + 1 < CELLS ? top + 1 : top;
	const float across = x - (float)left;
	const float down = y - (float)top;
	const uint32_t at[4] = { top * CELLS + left, top * CELLS + right, bottom * CELLS + left, bottom * CELLS + right };
	const float weights[4] = { (1.0f - across) * (1.0f - down), across * (1.0f - down), (1.0f - across) * down,
		across * down };
	// Between the cells about the place that have a height: one with none counts for nothing.
	float sum = 0.0f;
	float weight = 0.0f;
	for (uint32_t i = 0; i < 4; i++) {
		if (cells[at[i]] == ROADBED_NONE)
			continue;
		sum += weights[i] * cells[at[i]];
		weight += weights[i];
	}
	if (weight < 0.05f)
		return false;
	*metres = sum / weight;
	return true;
}

bool roadbed_road(const Roadbed *bed, const double towards[3], float *metres)
{
	return height_at(bed, bed->maps[bed->used].road, towards, metres);
}

bool roadbed_top(const Roadbed *bed, const double towards[3], float *metres)
{
	return height_at(bed, bed->maps[bed->used].top, towards, metres);
}
