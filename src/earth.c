#include "earth.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"

// How much longer the Earth's radius is at the equator than at a pole.
static const double POLAR_STRETCH = EARTH_RADIUS_M / EARTH_POLAR_RADIUS_M;
// A tile hidden by a sphere this size about the Earth's centre is behind the Earth: 3 km under the sea, as no land
// is lower.
static const float HIDING_RADIUS = 0.9995f;
// An error a tile set gives as too large to count, as Google's does for the tiles that hold nothing: more than any
// view allows.
static const double ERROR_MOST = 1e6;
// The stretch leaves a box's edges a little off their right angles, so the sphere about it is taken a little large.
static const float RADIUS_SLACK = 1.01f;
// How far past a box's faces a place may be and still be over the box's tile, in half edges.
static const double OVER_SLACK = 1.05;
// How much more a tile far from the eye may be wrong by than one close to (EarthView's relax_from).
static const float RELAX_MOST = 2.0f;
// What earth_surplus gives for a tile the Earth hides, and the most it gives.
static const float SURPLUS_HIDDEN = 1e6f;
// What is shown in a tile's place when no mesh over it is held, Earth radii: worse than any tile.
static const float SHOWN_NOTHING = 1e3f;
// The most pixels a tile's ground counts as wrong by, when its file is weighed against others.
static const float SHOWN_PIXELS_MOST = 65535.0f;
// A tile between one held and the one wanted is asked for where it is this many times finer than what shows.
static const float WORTH_FINER = 3.5f;

void earth_place(const double metres[3], double place[3])
{
	place[0] = metres[1] / EARTH_RADIUS_M;
	place[1] = metres[2] * POLAR_STRETCH / EARTH_RADIUS_M;
	place[2] = metres[0] / EARTH_RADIUS_M;
}

double earth_latitude(double sphere_latitude)
{
	const double limit = 1.5707;
	if (sphere_latitude > limit || sphere_latitude < -limit)
		return sphere_latitude;
	return atan(POLAR_STRETCH * tan(sphere_latitude));
}

double earth_sphere_latitude(double latitude)
{
	const double limit = 1.5707;
	if (latitude > limit || latitude < -limit)
		return latitude;
	return atan(tan(latitude) / POLAR_STRETCH);
}

bool earth_tree_create(EarthTree *tree, uint32_t nodes_max, uint32_t names_max)
{
	memset(tree, 0, sizeof *tree);
	if (nodes_max == 0 || names_max == 0)
		return false;
	tree->nodes = malloc((size_t)nodes_max * sizeof *tree->nodes);
	tree->names = malloc(names_max);
	if (!tree->nodes || !tree->names) {
		earth_tree_free(tree);
		return false;
	}
	tree->nodes_max = nodes_max;
	tree->names_max = names_max;
	earth_tree_clear(tree);
	return true;
}

void earth_tree_free(EarthTree *tree)
{
	free(tree->nodes);
	free(tree->names);
	free(tree->grafts);
	memset(tree, 0, sizeof *tree);
}

void earth_tree_clear(EarthTree *tree)
{
	tree->count = 0;
	// The first name is the empty one, which a tile with no file has.
	tree->names[0] = 0;
	tree->names_bytes = 1;
	tree->graft_count = 0;
	tree->full = false;
}

static uint32_t graft_of(const EarthTree *tree, uint32_t node);

void earth_tree_keep(EarthTree *tree, uint32_t node, uint32_t frame)
{
	if (tree->graft_count == 0 || node >= tree->count)
		return;
	// The set the tile is in, the set that set's own tile is in, and so on up to the first.
	for (uint32_t step = 0; step < 64; step++) {
		const uint32_t parent = tree->grafts[graft_of(tree, node)].parent;
		if (parent == EARTH_NONE || parent >= tree->count || tree->nodes[parent].seen_frame == frame)
			return;
		tree->nodes[parent].seen_frame = frame;
		node = parent;
	}
}

const char *earth_uri(const EarthTree *tree, uint32_t node)
{
	return node < tree->count ? tree->names + tree->nodes[node].uri : "";
}

// A tile set's twelve numbers of a box, or false.
static bool read_box(Json tile, double box[12])
{
	Json volume = { 0 };
	Json numbers = { 0 };
	Json number = { 0 };
	if (!json_member(tile, "boundingVolume", &volume) || !json_member(volume, "box", &numbers) ||
		!json_first(numbers, &number))
		return false;
	for (uint32_t i = 0; i < 12; i++) {
		if (!json_number(number, &box[i]))
			return false;
		if (i < 11 && !json_next(&number))
			return false;
	}
	return true;
}

// A tile with nothing in it and nothing under it.
static EarthNode empty_node(uint32_t depth)
{
	return (EarthNode){ .first_child = EARTH_NONE, .held = EARTH_NONE, .depth = (uint8_t)(depth < 255 ? depth : 255) };
}

// Reads a tile set's tile into a node the tree already has room for, and the tiles under it into new ones. False
// if the tile has no box.
static bool read_tile(EarthTree *tree, uint32_t index, Json tile, uint32_t depth)
{
	double box[12];
	if (!read_box(tile, box))
		return false;
	EarthNode node = empty_node(depth);
	earth_place(box, node.centre);
	double square = 0.0;
	for (uint32_t axis = 0; axis < 3; axis++) {
		double placed[3];
		earth_place(&box[3 + 3 * axis], placed);
		for (uint32_t k = 0; k < 3; k++) {
			node.axes[axis][k] = (float)placed[k];
			square += placed[k] * placed[k];
		}
	}
	node.radius = (float)sqrt(square) * RADIUS_SLACK;
	Json value = { 0 };
	double error = 0.0;
	if (json_member(tile, "geometricError", &value))
		(void)json_number(value, &error);
	error /= EARTH_RADIUS_M;
	node.error = (float)(error < ERROR_MOST ? error : ERROR_MOST);

	Json content = { 0 };
	char uri[EARTH_URI_MAX];
	if (json_member(tile, "content", &content) && json_member(content, "uri", &value) &&
		json_string(value, uri, sizeof uri) && uri[0]) {
		const size_t length = strlen(uri) + 1;
		if (tree->names_bytes + length > tree->names_max) {
			tree->full = true;
		} else {
			// A tile set's name ends in .json before whatever follows a question mark; the rest are meshes.
			const char *const query = strchr(uri, '?');
			const size_t path = query ? (size_t)(query - uri) : length - 1;
			node.content = path >= 5 && memcmp(uri + path - 5, ".json", 5) == 0 ? EARTH_CONTENT_TILESET :
				EARTH_CONTENT_MESH;
			node.uri = tree->names_bytes;
			memcpy(tree->names + tree->names_bytes, uri, length);
			tree->names_bytes += (uint32_t)length;
		}
	}

	Json children = { 0 };
	const size_t count = json_member(tile, "children", &children) ? json_count(children) : 0;
	if (count > 0 && count <= 0xFFFF && tree->count + count <= tree->nodes_max) {
		node.first_child = tree->count;
		node.child_count = (uint16_t)count;
		tree->count += (uint32_t)count;
	} else if (count > 0) {
		tree->full = true;
	}
	tree->nodes[index] = node;
	if (node.child_count == 0)
		return true;
	Json child = { 0 };
	bool more = json_first(children, &child);
	for (uint32_t i = 0; i < node.child_count; i++) {
		// A tile that can't be read holds nothing and has nothing under it.
		if (!more || !read_tile(tree, node.first_child + i, child, depth + 1))
			tree->nodes[node.first_child + i] = empty_node(depth + 1);
		more = more && json_next(&child);
	}
	return true;
}

void earth_tree_trim(EarthTree *tree)
{
	if (tree->count == 0)
		return;
	EarthNode *const nodes = realloc(tree->nodes, (size_t)tree->count * sizeof *tree->nodes);
	if (nodes) {
		tree->nodes = nodes;
		tree->nodes_max = tree->count;
	}
	char *const names = realloc(tree->names, tree->names_bytes);
	if (names) {
		tree->names = names;
		tree->names_max = tree->names_bytes;
	}
}

bool earth_tree_read(EarthTree *tree, const char *json, size_t size_bytes)
{
	earth_tree_clear(tree);
	Json root = { 0 };
	if (!json_member(json_text(json, size_bytes), "root", &root) || json_kind(root) != '{')
		return false;
	tree->count = 1;
	if (read_tile(tree, 0, root, 0))
		return true;
	tree->count = 0;
	return false;
}

bool earth_tree_graft(EarthTree *tree, uint32_t parent, const EarthTree *set)
{
	if (set->count == 0)
		return false;
	if (parent == EARTH_NONE ? tree->count != 0 : parent >= tree->count || tree->nodes[parent].child_count != 0)
		return false;
	if (tree->count + set->count > tree->nodes_max || tree->names_bytes + set->names_bytes > tree->names_max) {
		tree->full = true;
		return false;
	}
	if (!tree->grafts) {
		const uint32_t grafts_max = tree->nodes_max / 2 + 16;
		tree->grafts = malloc((size_t)grafts_max * sizeof *tree->grafts);
		if (!tree->grafts)
			return false;
		tree->grafts_max = grafts_max;
	}
	if (tree->graft_count == tree->grafts_max) {
		tree->full = true;
		return false;
	}
	const uint32_t base = tree->count;
	const uint32_t names = tree->names_bytes;
	const uint32_t depth = parent == EARTH_NONE ? 0 : (uint32_t)tree->nodes[parent].depth + 1;
	memcpy(tree->names + names, set->names, set->names_bytes);
	for (uint32_t i = 0; i < set->count; i++) {
		EarthNode node = set->nodes[i];
		if (node.first_child != EARTH_NONE)
			node.first_child += base;
		// A tile with no file has the set's first name, the empty one.
		node.uri += names;
		node.depth = (uint8_t)(node.depth + depth < 255 ? node.depth + depth : 255);
		tree->nodes[base + i] = node;
	}
	tree->count += set->count;
	tree->names_bytes += set->names_bytes;
	tree->grafts[tree->graft_count++] = (EarthGraft){ .parent = parent, .first_node = base, .first_name = names };
	if (parent != EARTH_NONE) {
		tree->nodes[parent].first_child = base;
		tree->nodes[parent].child_count = 1;
		tree->nodes[parent].state = EARTH_HELD;
	}
	return true;
}

// The set a tile came in: the last whose tiles start at or before it.
static uint32_t graft_of(const EarthTree *tree, uint32_t node)
{
	uint32_t low = 0;
	uint32_t high = tree->graft_count;
	while (high - low > 1) {
		const uint32_t middle = low + (high - low) / 2;
		if (tree->grafts[middle].first_node <= node)
			low = middle;
		else
			high = middle;
	}
	return low;
}

uint32_t earth_tree_prune(EarthTree *tree, uint32_t frame, uint32_t idle, uint32_t *remap)
{
	const uint32_t count = tree->count;
	const uint32_t graft_count = tree->graft_count;
	// Which sets go: one no view has gone under for so long, and every set under one that goes. The tile a set is
	// the file of is in a set taken before it, so one pass knows.
	uint32_t going = 0;
	for (uint32_t i = 0; i < graft_count; i++) {
		EarthGraft *const graft = &tree->grafts[i];
		graft->going = 0;
		if (graft->parent == EARTH_NONE || graft->parent >= count)
			continue;
		EarthNode *const parent = &tree->nodes[graft->parent];
		const bool under = graft->parent >= tree->grafts[0].first_node &&
			tree->grafts[graft_of(tree, graft->parent)].going != 0;
		if (!under && frame <= parent->seen_frame + idle)
			continue;
		graft->going = 1;
		going++;
		if (!under) {
			parent->first_child = EARTH_NONE;
			parent->child_count = 0;
			parent->state = EARTH_WAITING;
		}
	}
	if (going == 0) {
		for (uint32_t i = 0; i < count; i++)
			remap[i] = i;
		return 0;
	}

	// The sets that stay move down over those that go, in the order they were taken, and their names with them.
	uint32_t node_at = tree->grafts[0].first_node;
	uint32_t name_at = tree->grafts[0].first_name;
	uint32_t kept = 0;
	for (uint32_t i = 0; i < node_at; i++)
		remap[i] = i;
	for (uint32_t i = 0; i < graft_count; i++) {
		const EarthGraft graft = tree->grafts[i];
		const uint32_t nodes_end = i + 1 < graft_count ? tree->grafts[i + 1].first_node : count;
		const uint32_t names_end = i + 1 < graft_count ? tree->grafts[i + 1].first_name : tree->names_bytes;
		if (graft.going) {
			for (uint32_t node = graft.first_node; node < nodes_end; node++)
				remap[node] = EARTH_NONE;
			continue;
		}
		const uint32_t node_shift = graft.first_node - node_at;
		const uint32_t name_shift = graft.first_name - name_at;
		if (node_shift > 0)
			memmove(&tree->nodes[node_at], &tree->nodes[graft.first_node],
				(size_t)(nodes_end - graft.first_node) * sizeof tree->nodes[0]);
		if (name_shift > 0)
			memmove(tree->names + name_at, tree->names + graft.first_name, names_end - graft.first_name);
		for (uint32_t node = graft.first_node; node < nodes_end; node++) {
			remap[node] = node - node_shift;
			tree->nodes[node - node_shift].uri -= name_shift;
		}
		tree->grafts[kept++] = (EarthGraft){ .parent = graft.parent, .first_node = node_at, .first_name = name_at };
		node_at += nodes_end - graft.first_node;
		name_at += names_end - graft.first_name;
	}
	// A tile's own tiles, and a set's tile, are where they moved to: none of them went, or the tile would have.
	for (uint32_t node = 0; node < node_at; node++)
		if (tree->nodes[node].first_child != EARTH_NONE)
			tree->nodes[node].first_child = remap[tree->nodes[node].first_child];
	for (uint32_t i = 0; i < kept; i++)
		if (tree->grafts[i].parent != EARTH_NONE)
			tree->grafts[i].parent = remap[tree->grafts[i].parent];
	tree->count = node_at;
	tree->names_bytes = name_at;
	tree->graft_count = kept;
	tree->full = false;
	return count - node_at;
}

// Whether a place is under or over a tile: the point toward it as far from the Earth's centre as the box's middle
// is in the box.
static bool over(const EarthNode *node, const double direction[3])
{
	const double *const c = node->centre;
	const double away = sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
	const double from[3] = { direction[0] * away - c[0], direction[1] * away - c[1], direction[2] * away - c[2] };
	for (uint32_t axis = 0; axis < 3; axis++) {
		const float *const half = node->axes[axis];
		const double square = (double)half[0] * half[0] + (double)half[1] * half[1] + (double)half[2] * half[2];
		const double along = from[0] * half[0] + from[1] * half[1] + from[2] * half[2];
		if (square > 0.0 && fabs(along) > OVER_SLACK * square)
			return false;
	}
	return true;
}

static void find(const EarthTree *tree, uint32_t index, const double direction[3], uint32_t *best)
{
	const EarthNode *const node = &tree->nodes[index];
	if (!over(node, direction))
		return;
	if (node->content == EARTH_CONTENT_MESH && node->state == EARTH_HELD &&
		(*best == EARTH_NONE || node->depth > tree->nodes[*best].depth))
		*best = index;
	for (uint32_t i = 0; i < node->child_count; i++)
		find(tree, node->first_child + i, direction, best);
}

uint32_t earth_find(const EarthTree *tree, const double direction[3])
{
	uint32_t best = EARTH_NONE;
	if (tree->count > 0)
		find(tree, 0, direction, &best);
	return best;
}

typedef struct {
	EarthTree *tree;
	const EarthView *view;
	EarthChosen *chosen;
	uint32_t frame;
	// For each tile drawn: which of the list stands in over it, EARTH_NONE for none; and how far the eye is from it.
	uint32_t cover[EARTH_DRAWN_MAX];
	float distance[EARTH_DRAWN_MAX];
} Choice;

// How far the eye is from a tile's box, and the way from the eye to the box's middle.
static float box_distance(const EarthNode *node, const double eye[3], double exact[3])
{
	for (uint32_t k = 0; k < 3; k++)
		exact[k] = node->centre[k] - eye[k];
	const float to[3] = { (float)exact[0], (float)exact[1], (float)exact[2] };
	float outside = 0.0f;
	for (uint32_t axis = 0; axis < 3; axis++) {
		const float *const half = node->axes[axis];
		const float length = sqrtf(half[0] * half[0] + half[1] * half[1] + half[2] * half[2]);
		if (length <= 0.0f)
			continue;
		const float along = fabsf(to[0] * half[0] + to[1] * half[1] + to[2] * half[2]) / length;
		const float past = along - length;
		outside += past > 0.0f ? past * past : 0.0f;
	}
	return sqrtf(outside);
}

// Whether the Earth is between the eye and a tile: the line from the eye to the tile's middle passes deeper in the
// Earth than the tile reaches.
static bool behind_earth(const EarthNode *node, const double eye[3], const double exact[3])
{
	const float hides = HIDING_RADIUS - node->radius;
	if (hides <= 0.0f)
		return false;
	const double length_squared = exact[0] * exact[0] + exact[1] * exact[1] + exact[2] * exact[2];
	if (length_squared <= 0.0)
		return false;
	const double along = -(eye[0] * exact[0] + eye[1] * exact[1] + eye[2] * exact[2]) / length_squared;
	if (along <= 0.0 || along >= 1.0)
		return false;
	double nearest_squared = 0.0;
	for (uint32_t k = 0; k < 3; k++) {
		const double at = eye[k] + along * exact[k];
		nearest_squared += at * at;
	}
	return nearest_squared < (double)hides * (double)hides;
}

// Whether any of a tile can be in the view, and how far the eye is from its box.
static bool seen(const EarthNode *node, const EarthView *view, float *distance)
{
	double exact[3];
	*distance = box_distance(node, view->eye, exact);
	const float to[3] = { (float)exact[0], (float)exact[1], (float)exact[2] };
	const float radius = node->radius;
	const float ahead = to[0] * view->forward[0] + to[1] * view->forward[1] + to[2] * view->forward[2];
	if (ahead < -radius)
		return false;
	const float beside = fabsf(to[0] * view->right[0] + to[1] * view->right[1] + to[2] * view->right[2]);
	const float above = fabsf(to[0] * view->up[0] + to[1] * view->up[1] + to[2] * view->up[2]);
	if (beside > ahead * view->tan_half_x + radius * sqrtf(1.0f + view->tan_half_x * view->tan_half_x) ||
		above > ahead * view->tan_half_y + radius * sqrtf(1.0f + view->tan_half_y * view->tan_half_y))
		return false;
	return !behind_earth(node, view->eye, exact);
}

float earth_allowed(const EarthView *view, float distance)
{
	if (view->relax_from <= 0.0f || distance <= view->relax_from)
		return view->most_error;
	return view->most_error * fminf(distance / view->relax_from, RELAX_MOST);
}

float earth_surplus(const EarthNode *node, const EarthView *view)
{
	double exact[3];
	const float distance = box_distance(node, view->eye, exact);
	if (behind_earth(node, view->eye, exact))
		return SURPLUS_HIDDEN;
	// What the tile over it would be wrong by from here, were it looked at: tiles are wrong by half as much a
	// level, near enough.
	const float over_wrong_by = 2.0f * node->error * view->pixels / fmaxf(distance, 1e-9f);
	return fminf(earth_allowed(view, distance) / fmaxf(over_wrong_by, 1e-9f), SURPLUS_HIDDEN);
}

// Lists a tile whose file the view wants, among the most wanted. `shown` is what the finest mesh held over it is
// wrong by, Earth radii: what the view has of the tile's ground as it is. First what shows the worst, by half
// a doubling of the pixels it is wrong by, so a hole close by is filled before the far ground sharpens; of those,
// the coarser first, as one coarse tile covers what sixteen fine ones do; of a level, tile sets first, as nothing
// under one can be chosen without it; then the nearer.
static void want(Choice *choice, uint32_t index, float distance, float shown)
{
	const EarthNode *const node = &choice->tree->nodes[index];
	if (node->state == EARTH_FAILED && choice->frame < node->retry_frame)
		return;
	EarthChosen *const chosen = choice->chosen;
	chosen->wanted++;
	const float shown_pixels = fminf(shown * choice->view->pixels / fmaxf(distance, 1e-9f), SHOWN_PIXELS_MOST);
	const float weight = floorf(log2f(shown_pixels + 1.0f) * 2.0f) * 1024.0f + 2.0f * (float)(255 - node->depth) +
		(node->content == EARTH_CONTENT_TILESET ? 1.0f : 0.0f) + 0.5f / (1.0f + distance * 100.0f);
	uint32_t at = chosen->want_count;
	if (at == EARTH_WANTS_MAX) {
		if (weight <= chosen->want_weights[at - 1])
			return;
		at--;
	} else {
		chosen->want_count++;
	}
	for (; at > 0 && chosen->want_weights[at - 1] < weight; at--) {
		chosen->wants[at] = chosen->wants[at - 1];
		chosen->want_weights[at] = chosen->want_weights[at - 1];
	}
	chosen->wants[at] = index;
	chosen->want_weights[at] = weight;
}

static bool draw(Choice *choice, uint32_t index, float distance)
{
	EarthChosen *const chosen = choice->chosen;
	if (chosen->drawn_count < EARTH_DRAWN_MAX) {
		const uint32_t at = chosen->drawn_count++;
		chosen->drawn[at] = index;
		chosen->standing[at] = 0;
		chosen->marks[at] = 0;
		choice->cover[at] = EARTH_NONE;
		choice->distance[at] = distance;
		const uint32_t depth = choice->tree->nodes[index].depth;
		chosen->finest = depth > chosen->finest ? depth : chosen->finest;
	} else {
		chosen->too_many = true;
	}
	return true;
}

// Draws a tile behind the tiles under it that were listed from `first` on: it stands in for those that weren't.
static bool stand_in(Choice *choice, uint32_t index, float distance, uint32_t first)
{
	EarthChosen *const chosen = choice->chosen;
	const uint32_t at = chosen->drawn_count;
	(void)draw(choice, index, distance);
	if (chosen->drawn_count == at)
		return true;
	chosen->standing[at] = 1;
	chosen->standing_count++;
	for (uint32_t i = first; i < at; i++)
		if (choice->cover[i] == EARTH_NONE)
			choice->cover[i] = at;
	return true;
}

static void pass(Choice *choice, uint32_t index)
{
	EarthChosen *const chosen = choice->chosen;
	if (chosen->passed_count < EARTH_PASSED_MAX)
		chosen->passed[chosen->passed_count++] = index;
}

static bool choose(Choice *choice, uint32_t index, bool standing_in, float shown);

// Chooses among the tiles under one. True if they cover all the view sees of it.
static bool choose_under(Choice *choice, const EarthNode *node, bool standing_in, float shown)
{
	bool all = node->child_count > 0;
	for (uint32_t i = 0; i < node->child_count; i++)
		all = choose(choice, node->first_child + i, standing_in, shown) && all;
	return all;
}

// Chooses what is drawn for a tile and what is asked for. True if what was listed covers all the view sees of it.
// Standing in for a tile over it whose own mesh isn't held, a tile asks for nothing. `shown` is what the finest
// mesh held over the tile is wrong by, more than any tile is if there is none.
static bool choose(Choice *choice, uint32_t index, bool standing_in, float shown)
{
	const EarthNode *const node = &choice->tree->nodes[index];
	float distance = 0.0f;
	if (!seen(node, choice->view, &distance))
		return true;
	const bool held = node->state == EARTH_HELD;
	if (node->content == EARTH_CONTENT_TILESET) {
		if (held) {
			choice->tree->nodes[index].seen_frame = choice->frame;
			return choose_under(choice, node, standing_in, shown);
		}
		if (!standing_in)
			want(choice, index, distance, shown);
		return false;
	}
	// A tile with nothing of its own to draw is whatever is under it, as far as that goes.
	if (node->content == EARTH_CONTENT_NONE)
		return node->child_count == 0 || choose_under(choice, node, standing_in, shown);
	if (standing_in)
		return held ? draw(choice, index, distance) : choose_under(choice, node, true, shown);
	const float wrong_by = node->error * choice->view->pixels / fmaxf(distance, 1e-9f);
	if (wrong_by > earth_allowed(choice->view, distance) && node->child_count > 0) {
		// Too coarse: the tiles under it, as far as they are held, and itself behind them for the rest.
		const uint32_t first = choice->chosen->drawn_count;
		if (choose_under(choice, node, false, held ? node->error : shown)) {
			if (held)
				pass(choice, index);
			return true;
		}
		if (held)
			return stand_in(choice, index, distance, first);
		// Not held, and only of use until the finer ones come: worth its file where it is far finer than what
		// shows in its place, which leaves out every other level.
		if (shown >= node->error * WORTH_FINER)
			want(choice, index, distance, shown);
		return false;
	}
	if (held)
		return draw(choice, index, distance);
	want(choice, index, distance, shown);
	// Finer tiles held from before stand in for it until it comes, as far as they go.
	return choose_under(choice, node, true, shown);
}

// Works out each drawn tile's mark from which tile stands in over which. A tile standing in is listed after all
// it stands in over, so from the list's end each one's own stand-in is known before it is.
static void mark(Choice *choice)
{
	EarthChosen *const chosen = choice->chosen;
	if (chosen->standing_count == 0)
		return;
	// The kinds of ground: the tiles standing in with none over them, the nearest the greatest. With more of
	// them than there are kinds, neighbours in that order share one.
	uint32_t tops = 0;
	for (uint32_t i = 0; i < chosen->drawn_count; i++)
		tops += chosen->standing[i] && choice->cover[i] == EARTH_NONE;
	uint8_t deep[EARTH_DRAWN_MAX];
	uint8_t kind[EARTH_DRAWN_MAX];
	for (uint32_t i = chosen->drawn_count; i-- > 0;) {
		const uint32_t cover = choice->cover[i];
		if (chosen->standing[i] && cover == EARTH_NONE) {
			uint32_t nearer = 0;
			for (uint32_t k = 0; k < chosen->drawn_count; k++)
				nearer += k != i && chosen->standing[k] && choice->cover[k] == EARTH_NONE &&
					(choice->distance[k] < choice->distance[i] || (choice->distance[k] == choice->distance[i] && k < i));
			const uint32_t rank = tops > EARTH_MARK_KINDS ? nearer * EARTH_MARK_KINDS / tops : nearer;
			kind[i] = (uint8_t)(EARTH_MARK_KINDS - rank);
			deep[i] = 1;
		} else if (cover == EARTH_NONE) {
			kind[i] = 0;
			deep[i] = 0;
		} else {
			kind[i] = kind[cover];
			deep[i] = (uint8_t)(deep[cover] < EARTH_MARK_DEEP ? deep[cover] + 1 : (int)EARTH_MARK_DEEP);
			// A finer tile of the last depth still has a mark over its stand-in's.
			if (!chosen->standing[i] && deep[cover] == EARTH_MARK_DEEP)
				deep[i] = EARTH_MARK_DEEP + 1;
		}
		chosen->marks[i] = (uint8_t)(kind[i] * 16 + deep[i]);
	}
}

void earth_select(EarthTree *tree, const EarthView *view, uint32_t frame, EarthChosen *chosen)
{
	chosen->drawn_count = 0;
	chosen->standing_count = 0;
	chosen->passed_count = 0;
	chosen->want_count = 0;
	chosen->wanted = 0;
	chosen->finest = 0;
	chosen->whole = false;
	chosen->too_many = false;
	if (tree->count == 0)
		return;
	Choice choice = { .tree = tree, .view = view, .chosen = chosen, .frame = frame };
	chosen->whole = choose(&choice, 0, false, SHOWN_NOTHING);
	mark(&choice);
}

static void append(char *url, size_t room, size_t *length, const char *text)
{
	const size_t more = strlen(text);
	if (*length + more < room)
		memcpy(url + *length, text, more + 1);
	*length += more;
}

bool earth_address(char *url, size_t room, const char *server, const char *uri, const char *session, const char *key)
{
	if (room == 0)
		return false;
	url[0] = 0;
	// A name is a path on the server, or a whole address of its own.
	const bool whole = strncmp(uri, "https://", 8) == 0;
	if (!whole && uri[0] != '/')
		return false;
	size_t length = 0;
	if (!whole)
		append(url, room, &length, server);
	append(url, room, &length, uri);
	const char *between = strchr(uri, '?') ? "&" : "?";
	if (session[0] && !strstr(uri, "session=")) {
		append(url, room, &length, between);
		append(url, room, &length, "session=");
		append(url, room, &length, session);
		between = "&";
	}
	if (key[0] && !strstr(uri, "key=")) {
		append(url, room, &length, between);
		append(url, room, &length, "key=");
		append(url, room, &length, key);
	}
	if (length >= room) {
		url[0] = 0;
		return false;
	}
	return true;
}

static uint32_t le_u32(const uint8_t *bytes)
{
	return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static float le_float(const uint8_t *bytes)
{
	const uint32_t bits = le_u32(bytes);
	float value;
	memcpy(&value, &bits, sizeof value);
	return value;
}

static bool fail(char why[EARTH_WHY_MAX], const char *reason)
{
	(void)snprintf(why, EARTH_WHY_MAX, "%s", reason);
	return false;
}

// An array's element at an index, or false.
static bool element(Json array, uint32_t index, Json *found)
{
	bool more = json_first(array, found);
	for (uint32_t i = 0; more && i < index; i++)
		more = json_next(found);
	return more;
}

// An object's member as a whole number; `otherwise` if it has none.
static uint32_t member_u32(Json object, const char *name, uint32_t otherwise)
{
	Json value = { 0 };
	double number = 0.0;
	if (!json_member(object, name, &value) || !json_number(value, &number) || number < 0.0 || number > 4294967295.0)
		return otherwise;
	return (uint32_t)number;
}

typedef struct {
	Json accessors;
	Json views;
	const uint8_t *bin;
	uint32_t bin_bytes;
} Buffers;

// A buffer view's bytes, or false if they aren't all in the file.
static bool view_bytes(const Buffers *buffers, uint32_t index, const uint8_t **bytes, uint32_t *size_bytes,
	uint32_t *stride)
{
	Json view = { 0 };
	if (!element(buffers->views, index, &view))
		return false;
	const uint32_t offset = member_u32(view, "byteOffset", 0);
	const uint32_t length = member_u32(view, "byteLength", 0);
	if (offset > buffers->bin_bytes || length > buffers->bin_bytes - offset)
		return false;
	*bytes = buffers->bin + offset;
	*size_bytes = length;
	*stride = member_u32(view, "byteStride", 0);
	return true;
}

// An accessor's values, packed one after another: `count` of them, each `parts` numbers of the type
// `component` names. False if it isn't that, or isn't all in the file.
static bool accessor_bytes(const Buffers *buffers, uint32_t index, const char *type, uint32_t parts,
	uint32_t *component, const uint8_t **bytes, uint32_t *count)
{
	Json accessor = { 0 };
	Json value = { 0 };
	char name[8];
	if (!element(buffers->accessors, index, &accessor) || !json_member(accessor, "type", &value) ||
		!json_string(value, name, sizeof name) || strcmp(name, type) != 0)
		return false;
	*component = member_u32(accessor, "componentType", 0);
	const uint32_t width = *component == 5126 || *component == 5125 ? 4 : *component == 5123 ? 2 :
		*component == 5121 ? 1 : 0;
	const uint32_t view = member_u32(accessor, "bufferView", EARTH_NONE);
	const uint8_t *all = NULL;
	uint32_t all_bytes = 0;
	uint32_t stride = 0;
	if (width == 0 || view == EARTH_NONE || !view_bytes(buffers, view, &all, &all_bytes, &stride))
		return false;
	const uint32_t offset = member_u32(accessor, "byteOffset", 0);
	*count = member_u32(accessor, "count", 0);
	const uint32_t each = width * parts;
	if ((stride != 0 && stride != each) || offset > all_bytes || *count > (all_bytes - offset) / each)
		return false;
	*bytes = all + offset;
	return true;
}

// The picture a material shows, as its file's bytes; none is no failure.
static void material_picture(Json gltf, const Buffers *buffers, uint32_t material, EarthPart *part)
{
	Json list = { 0 };
	Json found = { 0 };
	Json value = { 0 };
	if (!json_member(gltf, "materials", &list) || !element(list, material, &found) ||
		!json_member(found, "pbrMetallicRoughness", &value) || !json_member(value, "baseColorTexture", &value))
		return;
	const uint32_t texture = member_u32(value, "index", EARTH_NONE);
	if (!json_member(gltf, "textures", &list) || !element(list, texture, &found))
		return;
	const uint32_t image = member_u32(found, "source", EARTH_NONE);
	if (!json_member(gltf, "images", &list) || !element(list, image, &found))
		return;
	const uint8_t *bytes = NULL;
	uint32_t size_bytes = 0;
	uint32_t stride = 0;
	if (!view_bytes(buffers, member_u32(found, "bufferView", EARTH_NONE), &bytes, &size_bytes, &stride))
		return;
	part->picture = bytes;
	part->picture_bytes = size_bytes;
}

// A node's place for its mesh: a matrix, a column after another, or three numbers, or nothing, which leaves the
// mesh where it is.
static bool read_place(Json node, EarthMesh *mesh, char why[EARTH_WHY_MAX])
{
	Json value = { 0 };
	Json number = { 0 };
	if (json_member(node, "rotation", &value) || json_member(node, "scale", &value))
		return fail(why, "its mesh is placed by a turn and not a matrix");
	if (json_member(node, "matrix", &value)) {
		double matrix[16];
		bool more = json_first(value, &number);
		for (uint32_t i = 0; i < 16; i++) {
			if (!more || !json_number(number, &matrix[i]))
				return fail(why, "its mesh's matrix is not sixteen numbers");
			more = json_next(&number);
		}
		for (uint32_t column = 0; column < 3; column++)
			for (uint32_t row = 0; row < 3; row++)
				mesh->turn[column][row] = matrix[column * 4 + row];
		memcpy(mesh->origin, &matrix[12], sizeof mesh->origin);
	} else if (json_member(node, "translation", &value)) {
		bool more = json_first(value, &number);
		for (uint32_t i = 0; i < 3; i++) {
			if (!more || !json_number(number, &mesh->origin[i]))
				return fail(why, "its mesh's place is not three numbers");
			more = json_next(&number);
		}
	}
	return true;
}

bool earth_mesh_read(const uint8_t *glb, size_t size_bytes, EarthMesh *mesh, char why[EARTH_WHY_MAX])
{
	// A header of three words, "glTF", 2 and the file's length, then a description in JSON and the numbers it
	// names, each after two words: its length and what it is.
	const size_t header = 12;
	const size_t chunk = 8;
	const uint32_t magic = 0x46546C67u;
	const uint32_t json_chunk = 0x4E4F534Au;
	const uint32_t bin_chunk = 0x004E4942u;
	memset(mesh, 0, sizeof *mesh);
	why[0] = 0;
	if (size_bytes < header + chunk || le_u32(glb) != magic || le_u32(glb + 4) != 2)
		return fail(why, "it is no binary glTF 2");
	const uint32_t json_bytes = le_u32(glb + header);
	if (le_u32(glb + header + 4) != json_chunk || json_bytes > size_bytes - header - chunk)
		return fail(why, "its description is cut short");
	const size_t bin_at = header + chunk + (size_t)json_bytes;
	if (size_bytes < bin_at + chunk || le_u32(glb + bin_at + 4) != bin_chunk ||
		le_u32(glb + bin_at) > size_bytes - bin_at - chunk)
		return fail(why, "its numbers are cut short");
	const Json gltf = json_text((const char *)glb + header + chunk, json_bytes);
	Buffers buffers = { .bin = glb + bin_at + chunk, .bin_bytes = le_u32(glb + bin_at) };
	Json value = { 0 };
	if (json_kind(gltf) != '{' || !json_member(gltf, "accessors", &buffers.accessors) ||
		!json_member(gltf, "bufferViews", &buffers.views))
		return fail(why, "its description names no numbers");
	if (json_member(gltf, "asset", &value) && json_member(value, "copyright", &value))
		(void)json_string(value, mesh->copyright, sizeof mesh->copyright);

	// The first node with a mesh places it.
	for (uint32_t k = 0; k < 3; k++)
		mesh->turn[k][k] = 1.0;
	Json nodes = { 0 };
	Json node = { 0 };
	uint32_t mesh_index = EARTH_NONE;
	for (bool more = json_member(gltf, "nodes", &nodes) && json_first(nodes, &node); more; more = json_next(&node)) {
		mesh_index = member_u32(node, "mesh", EARTH_NONE);
		if (mesh_index != EARTH_NONE)
			break;
	}
	if (mesh_index == EARTH_NONE)
		return fail(why, "it has no mesh");
	if (!read_place(node, mesh, why))
		return false;
	// A glTF's world has y up, and a tile's world, the Earth's own, has z up, through the north pole: whoever draws
	// 3D Tiles turns the one into the other, x to x, y to z and z to y's other way (3D Tiles 1.0, "glTF
	// transforms"). Google's matrix is the turn back, so its meshes' own axes are the Earth's.
	for (uint32_t column = 0; column < 3; column++) {
		const double up = mesh->turn[column][1];
		mesh->turn[column][1] = -mesh->turn[column][2];
		mesh->turn[column][2] = up;
	}
	const double up = mesh->origin[1];
	mesh->origin[1] = -mesh->origin[2];
	mesh->origin[2] = up;

	Json meshes = { 0 };
	Json found = { 0 };
	Json primitives = { 0 };
	Json primitive = { 0 };
	if (!json_member(gltf, "meshes", &meshes) || !element(meshes, mesh_index, &found) ||
		!json_member(found, "primitives", &primitives))
		return fail(why, "its mesh has no parts");
	for (bool more = json_first(primitives, &primitive); more && mesh->part_count < EARTH_PARTS_MAX;
		more = json_next(&primitive)) {
		EarthPart *const part = &mesh->parts[mesh->part_count];
		memset(part, 0, sizeof *part);
		Json attributes = { 0 };
		if (member_u32(primitive, "mode", 4) != 4 || !json_member(primitive, "attributes", &attributes))
			return fail(why, "a part of it is not triangles");
		uint32_t component = 0;
		uint32_t count = 0;
		if (!accessor_bytes(&buffers, member_u32(attributes, "POSITION", EARTH_NONE), "VEC3", 3, &component,
				&part->positions, &part->vertex_count) || component != 5126)
			return fail(why, "a part's vertices are not three floats each, all in the file");
		if (!accessor_bytes(&buffers, member_u32(attributes, "TEXCOORD_0", EARTH_NONE), "VEC2", 2, &component,
				&part->coords, &count) || component != 5126 || count != part->vertex_count)
			return fail(why, "a part's places in its picture are not two floats a vertex");
		if (!accessor_bytes(&buffers, member_u32(primitive, "indices", EARTH_NONE), "SCALAR", 1, &component,
				&part->indices, &part->index_count) || component == 5126)
			return fail(why, "a part's triangles are not whole numbers, all in the file");
		part->index_bytes = component == 5125 ? 4 : component == 5123 ? 2 : 1;
		part->index_count -= part->index_count % 3;
		for (uint32_t i = 0; i < part->index_count; i++)
			if (earth_mesh_index(part, i) >= part->vertex_count)
				return fail(why, "a triangle names a vertex its part hasn't");
		material_picture(gltf, &buffers, member_u32(primitive, "material", EARTH_NONE), part);
		if (part->vertex_count > 0 && part->index_count > 0)
			mesh->part_count++;
	}
	if (mesh->part_count == 0)
		return fail(why, "it has no triangles");
	return true;
}

void earth_mesh_origin(const EarthMesh *mesh, double origin[3])
{
	earth_place(mesh->origin, origin);
}

void earth_mesh_vertices(const EarthMesh *mesh, uint32_t part, float *vertices, EarthSpan *span)
{
	const EarthPart *const from_part = &mesh->parts[part];
	double origin[3];
	earth_mesh_origin(mesh, origin);
	for (uint32_t i = 0; i < from_part->vertex_count; i++) {
		const uint8_t *const at = from_part->positions + (size_t)i * 12;
		const double own[3] = { (double)le_float(at), (double)le_float(at + 4), (double)le_float(at + 8) };
		double metres[3];
		for (uint32_t row = 0; row < 3; row++)
			metres[row] = mesh->turn[0][row] * own[0] + mesh->turn[1][row] * own[1] + mesh->turn[2][row] * own[2];
		double from[3];
		earth_place(metres, from);
		float *const vertex = vertices + (size_t)i * EARTH_VERTEX_FLOATS;
		double away_squared = 0.0;
		double radius_squared = 0.0;
		for (uint32_t k = 0; k < 3; k++) {
			vertex[k] = (float)from[k];
			away_squared += from[k] * from[k];
			radius_squared += (origin[k] + from[k]) * (origin[k] + from[k]);
		}
		vertex[3] = le_float(from_part->coords + (size_t)i * 8);
		vertex[4] = le_float(from_part->coords + (size_t)i * 8 + 4);
		const double radius = sqrt(radius_squared);
		const float away = (float)sqrt(away_squared);
		span->count++;
		span->radius_sum += radius;
		span->highest = (float)radius > span->highest ? (float)radius : span->highest;
		span->reach = away > span->reach ? away : span->reach;
	}
}

uint32_t earth_mesh_index(const EarthPart *part, uint32_t i)
{
	const uint8_t *const at = part->indices + (size_t)i * part->index_bytes;
	if (part->index_bytes == 4)
		return le_u32(at);
	return part->index_bytes == 2 ? (uint32_t)at[0] | (uint32_t)at[1] << 8 : at[0];
}

// A vertex of a part in a grid's own measures: east and north of the mesh's middle, and its height above the
// sphere, all Earth radii.
static void grid_vertex(const EarthGrid *grid, const double origin[3], const float *vertex, float at[3])
{
	double east = 0.0;
	double north = 0.0;
	double radius_squared = 0.0;
	for (uint32_t k = 0; k < 3; k++) {
		east += (double)vertex[k] * grid->east[k];
		north += (double)vertex[k] * grid->north[k];
		radius_squared += (origin[k] + (double)vertex[k]) * (origin[k] + (double)vertex[k]);
	}
	at[0] = (float)east;
	at[1] = (float)north;
	at[2] = (float)(sqrt(radius_squared) - 1.0);
}

void earth_grid_make(EarthGrid *grid, const double origin[3], const EarthGridPart *parts, uint32_t part_count)
{
	memset(grid, 0, sizeof *grid);
	grid->radius = sqrt(origin[0] * origin[0] + origin[1] * origin[1] + origin[2] * origin[2]);
	if (grid->radius <= 0.0)
		return;
	const double up[3] = { origin[0] / grid->radius, origin[1] / grid->radius, origin[2] / grid->radius };
	// East is across the pole's axis and the way up, north across those two: as the camera has them.
	const double level = sqrt(up[0] * up[0] + up[2] * up[2]);
	grid->east[0] = level > 1e-9 ? up[2] / level : 1.0;
	grid->east[2] = level > 1e-9 ? -up[0] / level : 0.0;
	grid->north[0] = up[1] * grid->east[2] - up[2] * grid->east[1];
	grid->north[1] = up[2] * grid->east[0] - up[0] * grid->east[2];
	grid->north[2] = up[0] * grid->east[1] - up[1] * grid->east[0];

	// What the mesh spans along the ground.
	float low[2] = { 1e30f, 1e30f };
	float high[2] = { -1e30f, -1e30f };
	uint32_t count = 0;
	for (uint32_t p = 0; p < part_count; p++) {
		for (uint32_t i = 0; i < parts[p].vertex_count; i++, count++) {
			float at[3];
			grid_vertex(grid, origin, parts[p].vertices + (size_t)i * EARTH_VERTEX_FLOATS, at);
			for (uint32_t axis = 0; axis < 2; axis++) {
				low[axis] = at[axis] < low[axis] ? at[axis] : low[axis];
				high[axis] = at[axis] > high[axis] ? at[axis] : high[axis];
			}
		}
	}
	if (count == 0 || high[0] <= low[0] || high[1] <= low[1])
		return;
	for (uint32_t axis = 0; axis < 2; axis++) {
		grid->first[axis] = low[axis];
		grid->cells_per[axis] = (float)EARTH_GRID_CELLS / (high[axis] - low[axis]);
	}

	// Each cell's height: the highest vertex in it, and the highest of the triangles that lie over its middle.
	static const float none = -1e30f;
	float heights[EARTH_GRID_CELLS * EARTH_GRID_CELLS];
	for (uint32_t i = 0; i < EARTH_GRID_CELLS * EARTH_GRID_CELLS; i++)
		heights[i] = none;
	for (uint32_t p = 0; p < part_count; p++) {
		const EarthGridPart *const part = &parts[p];
		for (uint32_t i = 0; i + 2 < part->index_count; i += 3) {
			float x[3];
			float y[3];
			float h[3];
			float least[2] = { 1e30f, 1e30f };
			float most[2] = { -1e30f, -1e30f };
			bool whole = true;
			for (uint32_t corner = 0; corner < 3 && whole; corner++) {
				const uint32_t index = part->indices[i + corner];
				whole = index < part->vertex_count;
				if (!whole)
					break;
				float at[3];
				grid_vertex(grid, origin, part->vertices + (size_t)index * EARTH_VERTEX_FLOATS, at);
				x[corner] = (at[0] - grid->first[0]) * grid->cells_per[0];
				y[corner] = (at[1] - grid->first[1]) * grid->cells_per[1];
				h[corner] = at[2];
				least[0] = x[corner] < least[0] ? x[corner] : least[0];
				least[1] = y[corner] < least[1] ? y[corner] : least[1];
				most[0] = x[corner] > most[0] ? x[corner] : most[0];
				most[1] = y[corner] > most[1] ? y[corner] : most[1];
				int32_t cell_x = (int32_t)x[corner];
				int32_t cell_y = (int32_t)y[corner];
				cell_x = cell_x < 0 ? 0 : cell_x >= EARTH_GRID_CELLS ? EARTH_GRID_CELLS - 1 : cell_x;
				cell_y = cell_y < 0 ? 0 : cell_y >= EARTH_GRID_CELLS ? EARTH_GRID_CELLS - 1 : cell_y;
				float *const cell = &heights[cell_y * EARTH_GRID_CELLS + cell_x];
				*cell = h[corner] > *cell ? h[corner] : *cell;
			}
			if (!whole)
				continue;
			// Twice the triangle's area on the ground: a wall has none, and is in the grid by its corners.
			const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
			if (fabsf(area) < 1e-6f)
				continue;
			// The cells whose middles the triangle's box holds.
			int32_t first_x = (int32_t)ceilf(least[0] - 0.5f);
			int32_t first_y = (int32_t)ceilf(least[1] - 0.5f);
			int32_t last_x = (int32_t)floorf(most[0] - 0.5f);
			int32_t last_y = (int32_t)floorf(most[1] - 0.5f);
			first_x = first_x < 0 ? 0 : first_x;
			first_y = first_y < 0 ? 0 : first_y;
			last_x = last_x >= EARTH_GRID_CELLS ? EARTH_GRID_CELLS - 1 : last_x;
			last_y = last_y >= EARTH_GRID_CELLS ? EARTH_GRID_CELLS - 1 : last_y;
			for (int32_t cell_y = first_y; cell_y <= last_y; cell_y++) {
				for (int32_t cell_x = first_x; cell_x <= last_x; cell_x++) {
					const float px = (float)cell_x + 0.5f;
					const float py = (float)cell_y + 0.5f;
					const float w0 = ((x[1] - px) * (y[2] - py) - (x[2] - px) * (y[1] - py)) / area;
					const float w1 = ((x[2] - px) * (y[0] - py) - (x[0] - px) * (y[2] - py)) / area;
					const float w2 = 1.0f - w0 - w1;
					if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f)
						continue;
					const float over = w0 * h[0] + w1 * h[1] + w2 * h[2];
					float *const cell = &heights[cell_y * EARTH_GRID_CELLS + cell_x];
					*cell = over > *cell ? over : *cell;
				}
			}
		}
	}
	float lowest = 1e30f;
	float highest = -1e30f;
	for (uint32_t i = 0; i < EARTH_GRID_CELLS * EARTH_GRID_CELLS; i++) {
		if (heights[i] == none)
			continue;
		lowest = heights[i] < lowest ? heights[i] : lowest;
		highest = heights[i] > highest ? heights[i] : highest;
	}
	if (highest < lowest)
		return;
	grid->low = lowest;
	// Level ground has a span too, so that a share of it is a number.
	grid->span = highest - lowest > 1e-12f ? highest - lowest : 1e-12f;
	for (uint32_t i = 0; i < EARTH_GRID_CELLS * EARTH_GRID_CELLS; i++)
		grid->heights[i] = heights[i] == none ? EARTH_GRID_NONE
			: (uint16_t)(1.0f + (heights[i] - lowest) / grid->span * 65534.0f + 0.5f);
}

bool earth_grid_height(const EarthGrid *grid, const double direction[3], float *height)
{
	if (grid->span <= 0.0f)
		return false;
	// The place as far out as the mesh's middle is, east and north of it.
	const double east = (direction[0] * grid->east[0] + direction[1] * grid->east[1] + direction[2] * grid->east[2]) *
		grid->radius;
	const double north =
		(direction[0] * grid->north[0] + direction[1] * grid->north[1] + direction[2] * grid->north[2]) * grid->radius;
	// The other side of the Earth has the same east and north of the middle: up is east across north.
	const double up[3] = { grid->east[1] * grid->north[2] - grid->east[2] * grid->north[1],
		grid->east[2] * grid->north[0] - grid->east[0] * grid->north[2],
		grid->east[0] * grid->north[1] - grid->east[1] * grid->north[0] };
	if (direction[0] * up[0] + direction[1] * up[1] + direction[2] * up[2] < 0.5)
		return false;
	// In cells, from the first cell's middle.
	const float x = ((float)east - grid->first[0]) * grid->cells_per[0] - 0.5f;
	const float y = ((float)north - grid->first[1]) * grid->cells_per[1] - 0.5f;
	if (x < -0.5f || y < -0.5f || x > (float)EARTH_GRID_CELLS - 0.5f || y > (float)EARTH_GRID_CELLS - 0.5f)
		return false;
	const float clamped_x = x < 0.0f ? 0.0f : x > (float)(EARTH_GRID_CELLS - 1) ? (float)(EARTH_GRID_CELLS - 1) : x;
	const float clamped_y = y < 0.0f ? 0.0f : y > (float)(EARTH_GRID_CELLS - 1) ? (float)(EARTH_GRID_CELLS - 1) : y;
	const uint32_t left = (uint32_t)clamped_x;
	const uint32_t top = (uint32_t)clamped_y;
	const uint32_t right = left + 1 < EARTH_GRID_CELLS ? left + 1 : left;
	const uint32_t bottom = top + 1 < EARTH_GRID_CELLS ? top + 1 : top;
	const float across = clamped_x - (float)left;
	const float down = clamped_y - (float)top;
	const uint32_t cells[4] = { top * EARTH_GRID_CELLS + left, top * EARTH_GRID_CELLS + right,
		bottom * EARTH_GRID_CELLS + left, bottom * EARTH_GRID_CELLS + right };
	const float weights[4] = { (1.0f - across) * (1.0f - down), across * (1.0f - down), (1.0f - across) * down,
		across * down };
	// Between the cells about the place that have a height: one with none counts for nothing.
	float sum = 0.0f;
	float weight = 0.0f;
	for (uint32_t i = 0; i < 4; i++) {
		if (grid->heights[cells[i]] == EARTH_GRID_NONE)
			continue;
		sum += weights[i] * (float)(grid->heights[cells[i]] - 1);
		weight += weights[i];
	}
	if (weight < 0.05f)
		return false;
	*height = grid->low + grid->span * (sum / weight / 65534.0f);
	return true;
}

typedef struct {
	const EarthTree *tree;
	const double *place;
	float reach;
	float error_most;
	uint32_t *nodes;
	uint8_t *marks;
	uint32_t room;
	uint32_t count;
	bool full;
} MapChoice;

static void map_add(MapChoice *choice, uint32_t index, uint8_t mark)
{
	if (choice->count >= choice->room) {
		choice->full = true;
		return;
	}
	choice->nodes[choice->count] = index;
	choice->marks[choice->count] = mark;
	choice->count++;
}

// Whether what of the ground about the place lies in a tile is drawn by the tiles chosen in or under it.
static bool map_walk(MapChoice *choice, uint32_t index)
{
	const EarthNode *const node = &choice->tree->nodes[index];
	double exact[3];
	if (box_distance(node, choice->place, exact) > choice->reach)
		return true;
	const bool held = node->content == EARTH_CONTENT_MESH && node->state == EARTH_HELD;
	if (held && node->error <= choice->error_most) {
		map_add(choice, index, EARTH_MAP_FINE);
		return true;
	}
	bool whole = node->child_count > 0;
	for (uint32_t i = 0; i < node->child_count; i++)
		whole = map_walk(choice, node->first_child + i) && whole;
	if (whole || !held)
		return whole;
	// The tile stands in where the finer ones under it don't reach: the deeper of two such wins.
	map_add(choice, index, (uint8_t)(node->depth + 1 < EARTH_MAP_FINE ? node->depth + 1 : EARTH_MAP_FINE - 1));
	return true;
}

uint32_t earth_map_tiles(const EarthTree *tree, const double place[3], float reach, float error_most,
	uint32_t *nodes, uint8_t *marks, uint32_t room)
{
	MapChoice choice = { .tree = tree, .place = place, .reach = reach, .nodes = nodes, .marks = marks, .room = room };
	// Tiles as fine as the map asks for first; if those are more than there is room for, as when the tiles of
	// the levels between were never fetched, coarser ones will do, twice as coarse at a time.
	for (uint32_t coarser = 0; coarser < EARTH_MAP_TRIES; coarser++) {
		choice.count = 0;
		choice.full = false;
		choice.error_most = error_most * (float)(1u << coarser);
		if (tree->count > 0)
			map_walk(&choice, 0);
		if (!choice.full)
			break;
	}
	// The greatest marks first, as they are to be drawn: an insertion sort of a few tiles.
	for (uint32_t i = 1; i < choice.count; i++) {
		const uint32_t node = nodes[i];
		const uint8_t mark = marks[i];
		uint32_t at = i;
		for (; at > 0 && marks[at - 1] < mark; at--) {
			nodes[at] = nodes[at - 1];
			marks[at] = marks[at - 1];
		}
		nodes[at] = node;
		marks[at] = mark;
	}
	return choice.count;
}

// A grid's cells are no more than this across for a tree to be told by them, metres; the ground under what
// stands on it is found by taking off whatever is narrower than twice this far, so many cells at the most;
// a crown starts this far over that ground and is whole from this far; and a mesh's last cells sway less,
// to nothing at its edge, where the next mesh's vertices would not go with them.
static const float FOLIAGE_CELL_MOST_M = 2.6f;
static const float FOLIAGE_OPEN_M = 12.0f;
enum { FOLIAGE_OPEN_CELLS_MOST = 9 };
static const float FOLIAGE_OVER_M = 1.5f;
static const float FOLIAGE_WHOLE_M = 5.0f;
static const float FOLIAGE_EDGE_CELLS = 1.5f;
// How much of the way leaves stand out of a crown is up, beside the way out of its side.
static const float CROWN_UPWARD = 0.35f;
static const float FOLIAGE_NONE = 1e30f;

uint8_t earth_leafy(uint32_t argb)
{
	const int32_t red = (int32_t)(argb >> 16 & 0xFF);
	const int32_t green = (int32_t)(argb >> 8 & 0xFF);
	const int32_t blue = (int32_t)(argb & 0xFF);
	// Far greener than it is red or blue, as earth.frag has it; and no bluer than it is red, by much, which
	// a copper roof is and a leaf isn't.
	int32_t leafy = (green - (red > blue ? red : blue)) * 6;
	leafy = leafy < 0 ? 0 : leafy > 255 ? 255 : leafy;
	const int32_t bluer = blue - red;
	const int32_t kept = bluer <= 0 ? 24 : bluer >= 24 ? 0 : 24 - bluer;
	return (uint8_t)(leafy * kept / 24);
}

// The least, or the greatest, of each cell and those within `reach` cells of it along a row or a column,
// leaving out the cells that have nothing.
static void foliage_spread(const float *from, float *to, uint32_t reach, bool along_rows, bool least)
{
	for (uint32_t row = 0; row < EARTH_GRID_CELLS; row++) {
		for (uint32_t column = 0; column < EARTH_GRID_CELLS; column++) {
			const uint32_t at = along_rows ? column : row;
			const uint32_t first = at > reach ? at - reach : 0;
			const uint32_t last = at + reach < EARTH_GRID_CELLS ? at + reach : EARTH_GRID_CELLS - 1;
			float found = FOLIAGE_NONE;
			for (uint32_t other = first; other <= last; other++) {
				const float value = from[along_rows ? row * EARTH_GRID_CELLS + other : other * EARTH_GRID_CELLS + column];
				if (value != FOLIAGE_NONE && (found == FOLIAGE_NONE || (least ? value < found : value > found)))
					found = value;
			}
			to[row * EARTH_GRID_CELLS + column] = found;
		}
	}
}

uint32_t earth_foliage(const EarthGrid *grid, const double origin[3], const EarthFoliagePart *parts,
	uint32_t part_count)
{
	// earth.vert takes a vertex's level from the whole twos of its first picture coordinate.
	for (uint32_t p = 0; p < part_count; p++) {
		for (uint32_t i = 0; i < parts[p].vertex_count; i++) {
			float *const u = &parts[p].vertices[(size_t)i * EARTH_VERTEX_FLOATS + 3];
			*u = *u >= 0.0f ? (*u <= 1.0f ? *u : 1.0f) : 0.0f;
		}
	}
	if (!grid || grid->span <= 0.0f || grid->cells_per[0] <= 0.0f || grid->cells_per[1] <= 0.0f)
		return 0;
	const float cell_m[2] = { (float)(EARTH_RADIUS_M / grid->cells_per[0]),
		(float)(EARTH_RADIUS_M / grid->cells_per[1]) };
	if (cell_m[0] > FOLIAGE_CELL_MOST_M || cell_m[1] > FOLIAGE_CELL_MOST_M)
		return 0;
	enum { CELLS = EARTH_GRID_CELLS * EARTH_GRID_CELLS };
	float *const work = malloc((size_t)CELLS * 4 * sizeof work[0]);
	if (!work)
		return 0;
	float *const ground = work;
	float *const spare = work + CELLS;
	float *const leaf_sum = work + CELLS * 2;
	float *const leaf_count = work + CELLS * 3;

	// The ground under what stands on it: the least about each cell, then the greatest of those, which takes
	// a tree and a lamp post off and leaves a slope and a wide roof as they are.
	for (uint32_t i = 0; i < CELLS; i++)
		spare[i] = grid->heights[i] == EARTH_GRID_NONE ? FOLIAGE_NONE
			: grid->low + grid->span * ((float)(grid->heights[i] - 1) / 65534.0f);
	uint32_t reach[2];
	for (uint32_t axis = 0; axis < 2; axis++) {
		reach[axis] = (uint32_t)ceilf(FOLIAGE_OPEN_M / cell_m[axis]);
		reach[axis] = reach[axis] > FOLIAGE_OPEN_CELLS_MOST ? FOLIAGE_OPEN_CELLS_MOST : reach[axis];
	}
	foliage_spread(spare, ground, reach[0], true, true);
	foliage_spread(ground, spare, reach[1], false, true);
	foliage_spread(spare, ground, reach[0], true, false);
	foliage_spread(ground, spare, reach[1], false, false);
	// A roof's edge is in cells that are mostly wall, and those the taking-off lowers: a vertex is measured
	// from the highest ground of its cell and the cells next to it, so a roof's edge is on its roof.
	foliage_spread(spare, ground, 1, true, false);
	foliage_spread(ground, spare, 1, false, false);
	memcpy(ground, spare, (size_t)CELLS * sizeof ground[0]);

	// How leafy the picture is over each cell, from the vertices in it.
	memset(leaf_sum, 0, (size_t)CELLS * 2 * sizeof leaf_sum[0]);
	for (uint32_t pass = 0; pass < 2; pass++) {
		uint32_t leaves = 0;
		for (uint32_t p = 0; p < part_count; p++) {
			const EarthFoliagePart *const part = &parts[p];
			for (uint32_t i = 0; i < part->vertex_count && part->leafy; i++) {
				float *const vertex = part->vertices + (size_t)i * EARTH_VERTEX_FLOATS;
				float at[3];
				grid_vertex(grid, origin, vertex, at);
				const float x = (at[0] - grid->first[0]) * grid->cells_per[0];
				const float y = (at[1] - grid->first[1]) * grid->cells_per[1];
				int32_t cell_x = (int32_t)x;
				int32_t cell_y = (int32_t)y;
				cell_x = cell_x < 0 ? 0 : cell_x >= EARTH_GRID_CELLS ? EARTH_GRID_CELLS - 1 : cell_x;
				cell_y = cell_y < 0 ? 0 : cell_y >= EARTH_GRID_CELLS ? EARTH_GRID_CELLS - 1 : cell_y;
				const uint32_t cell = (uint32_t)cell_y * EARTH_GRID_CELLS + (uint32_t)cell_x;
				const float own = (float)part->leafy[i] / 255.0f;
				if (pass == 0) {
					leaf_sum[cell] += own;
					leaf_count[cell] += 1.0f;
					continue;
				}
				if (ground[cell] == FOLIAGE_NONE || leaf_count[cell] <= 0.0f)
					continue;
				// A crown: over the ground, green itself and among green, and not at the mesh's edge.
				const float over_m = (at[2] - ground[cell]) * (float)EARTH_RADIUS_M;
				const float rise = (over_m - FOLIAGE_OVER_M) / (FOLIAGE_WHOLE_M - FOLIAGE_OVER_M);
				const float about = leaf_sum[cell] / leaf_count[cell] * 3.0f - 0.2f;
				const float itself = own * 3.0f - 0.2f;
				float edge = x < y ? x : y;
				edge = (float)EARTH_GRID_CELLS - x < edge ? (float)EARTH_GRID_CELLS - x : edge;
				edge = (float)EARTH_GRID_CELLS - y < edge ? (float)EARTH_GRID_CELLS - y : edge;
				edge /= FOLIAGE_EDGE_CELLS;
				const float share = fminf(fmaxf(rise, 0.0f), 1.0f) * fminf(fmaxf(about, 0.0f), 1.0f) *
					fminf(fmaxf(itself, 0.0f), 1.0f) * fminf(fmaxf(edge, 0.0f), 1.0f);
				const uint32_t level = (uint32_t)(share * (float)EARTH_LEAF_LEVELS + 0.5f);
				vertex[3] += 2.0f * (float)level;
				leaves += level > 0;
			}
		}
		if (pass == 1) {
			free(work);
			return leaves;
		}
	}
	free(work);
	return 0;
}

// What a lump is (earth.h): the ground under it is the grid with whatever is narrower than twice this far
// taken off, so many cells at the most; a cell is one from this far over that ground and up to this far, over
// which it is a wall, a roof or a tree; a vertex goes down from this far over the ground; one whose picture
// is this leafy or more is a hedge and stays; and a mesh's last cells go down less, to nothing at its edge.
static const float LUMP_OPEN_M = 3.0f;
enum { LUMP_OPEN_CELLS_MOST = 6 };
static const float LUMP_LEAST_M = 0.30f;
static const float LUMP_MOST_M = 2.9f;
static const float LUMP_VERTEX_LEAST_M = 0.12f;
static const uint8_t LUMP_LEAFY_MOST = 48;
static const float LUMP_EDGE_CELLS = 1.5f;
// Where the ground itself steps by this much from a cell to the next, metres, there is a wall, and nothing in
// that cell or the next goes down: a car parked against a wall stays, and the wall's foot isn't dragged.
static const float LUMP_WALL_M = 1.2f;
// The ground's grey is taken from vertices within this far of the ground whose colour's greatest and least
// parts are no further apart than this, of 255, and whose light is within these.
static const float LUMP_GROUND_M = 0.15f;
enum { LUMP_GREY_APART_MOST = 30, LUMP_GREY_DARKEST = 26, LUMP_GREY_LIGHTEST = 180 };

// The ground at a place of the grid, in cells from its first corner, between the cells about it that have
// any. FOLIAGE_NONE where none has.
static float lump_ground(const float *ground, float x, float y)
{
	const float most = (float)(EARTH_GRID_CELLS - 1);
	const float at_x = fminf(fmaxf(x - 0.5f, 0.0f), most);
	const float at_y = fminf(fmaxf(y - 0.5f, 0.0f), most);
	const uint32_t left = (uint32_t)at_x;
	const uint32_t top = (uint32_t)at_y;
	const uint32_t right = left + 1 < EARTH_GRID_CELLS ? left + 1 : left;
	const uint32_t bottom = top + 1 < EARTH_GRID_CELLS ? top + 1 : top;
	const float across = at_x - (float)left;
	const float down = at_y - (float)top;
	const uint32_t cells[4] = { top * EARTH_GRID_CELLS + left, top * EARTH_GRID_CELLS + right,
		bottom * EARTH_GRID_CELLS + left, bottom * EARTH_GRID_CELLS + right };
	const float weights[4] = { (1.0f - across) * (1.0f - down), across * (1.0f - down), (1.0f - across) * down,
		across * down };
	float sum = 0.0f;
	float weight = 0.0f;
	for (uint32_t i = 0; i < 4; i++) {
		if (ground[cells[i]] == FOLIAGE_NONE)
			continue;
		sum += weights[i] * ground[cells[i]];
		weight += weights[i];
	}
	return weight < 0.05f ? FOLIAGE_NONE : sum / weight;
}

void earth_lumps(const EarthGrid *grid, const double origin[3], const EarthFoliagePart *parts,
	uint32_t part_count, EarthLumps *lumps)
{
	*lumps = (EarthLumps){ .grey = { 0.30f, 0.30f, 0.31f } };
	// earth.vert takes a vertex's level from the whole twos of its second picture coordinate.
	for (uint32_t p = 0; p < part_count; p++) {
		for (uint32_t i = 0; i < parts[p].vertex_count; i++) {
			float *const v = &parts[p].vertices[(size_t)i * EARTH_VERTEX_FLOATS + 4];
			*v = *v >= 0.0f ? (*v <= 1.0f ? *v : 1.0f) : 0.0f;
		}
	}
	if (!grid || grid->span <= 0.0f || grid->cells_per[0] <= 0.0f || grid->cells_per[1] <= 0.0f)
		return;
	const float cell_m[2] = { (float)(EARTH_RADIUS_M / grid->cells_per[0]),
		(float)(EARTH_RADIUS_M / grid->cells_per[1]) };
	if (cell_m[0] > FOLIAGE_CELL_MOST_M || cell_m[1] > FOLIAGE_CELL_MOST_M)
		return;
	enum { CELLS = EARTH_GRID_CELLS * EARTH_GRID_CELLS };
	float *const work = malloc((size_t)CELLS * 4 * sizeof work[0]);
	if (!work)
		return;
	float *const ground = work;
	float *const spare = work + CELLS;
	float *const lumpy = work + CELLS * 2;
	float *const tall = work + CELLS * 3;

	// The ground under what stands on it, as earth_foliage finds it, with less taken off: a car and a van go,
	// and a house stays.
	for (uint32_t i = 0; i < CELLS; i++)
		lumpy[i] = grid->heights[i] == EARTH_GRID_NONE ? FOLIAGE_NONE
			: grid->low + grid->span * ((float)(grid->heights[i] - 1) / 65534.0f);
	uint32_t reach[2];
	for (uint32_t axis = 0; axis < 2; axis++) {
		reach[axis] = (uint32_t)ceilf(LUMP_OPEN_M / cell_m[axis]);
		reach[axis] = reach[axis] > LUMP_OPEN_CELLS_MOST ? LUMP_OPEN_CELLS_MOST : reach[axis];
	}
	foliage_spread(lumpy, ground, reach[0], true, true);
	foliage_spread(ground, spare, reach[1], false, true);
	foliage_spread(spare, ground, reach[0], true, false);
	foliage_spread(ground, spare, reach[1], false, false);
	memcpy(ground, spare, (size_t)CELLS * sizeof ground[0]);
	// Which cells are a lump or next to one, and which are as tall as a wall or next to one: 1 or 0.
	for (uint32_t i = 0; i < CELLS; i++) {
		const bool known = lumpy[i] != FOLIAGE_NONE && ground[i] != FOLIAGE_NONE;
		const float over_m = known ? (lumpy[i] - ground[i]) * (float)EARTH_RADIUS_M : 0.0f;
		lumpy[i] = known && over_m >= LUMP_LEAST_M && over_m <= LUMP_MOST_M ? 1.0f : 0.0f;
		tall[i] = known && over_m > LUMP_MOST_M ? 1.0f : 0.0f;
		for (uint32_t side = 0; side < 4 && ground[i] != FOLIAGE_NONE && tall[i] < 0.5f; side++) {
			const uint32_t column = i % EARTH_GRID_CELLS;
			const uint32_t row = i / EARTH_GRID_CELLS;
			if ((side == 0 && column == 0) || (side == 1 && column + 1 == EARTH_GRID_CELLS) || (side == 2 && row == 0) ||
				(side == 3 && row + 1 == EARTH_GRID_CELLS))
				continue;
			const uint32_t next = side == 0 ? i - 1 : side == 1 ? i + 1 : side == 2 ? i - EARTH_GRID_CELLS :
				i + EARTH_GRID_CELLS;
			if (ground[next] != FOLIAGE_NONE &&
				fabsf(ground[i] - ground[next]) * (float)EARTH_RADIUS_M > LUMP_WALL_M)
				tall[i] = 1.0f;
		}
	}
	foliage_spread(lumpy, spare, 1, true, false);
	foliage_spread(spare, lumpy, 1, false, false);
	foliage_spread(tall, spare, 1, true, false);
	foliage_spread(spare, tall, 1, false, false);

	double grey[3] = { 0.0, 0.0, 0.0 };
	uint32_t greys = 0;
	for (uint32_t p = 0; p < part_count; p++) {
		const EarthFoliagePart *const part = &parts[p];
		for (uint32_t i = 0; i < part->vertex_count; i++) {
			float *const vertex = part->vertices + (size_t)i * EARTH_VERTEX_FLOATS;
			float at[3];
			grid_vertex(grid, origin, vertex, at);
			const float x = (at[0] - grid->first[0]) * grid->cells_per[0];
			const float y = (at[1] - grid->first[1]) * grid->cells_per[1];
			const float under = lump_ground(ground, x, y);
			if (under == FOLIAGE_NONE)
				continue;
			const float over_m = (at[2] - under) * (float)EARTH_RADIUS_M;
			if (part->shade && fabsf(over_m) < LUMP_GROUND_M) {
				const int32_t red = (int32_t)(part->shade[i] >> 16 & 0xFF);
				const int32_t green = (int32_t)(part->shade[i] >> 8 & 0xFF);
				const int32_t blue = (int32_t)(part->shade[i] & 0xFF);
				const int32_t most = red > green ? (red > blue ? red : blue) : (green > blue ? green : blue);
				const int32_t least = red < green ? (red < blue ? red : blue) : (green < blue ? green : blue);
				if (most - least <= LUMP_GREY_APART_MOST && most >= LUMP_GREY_DARKEST && most <= LUMP_GREY_LIGHTEST) {
					grey[0] += (double)red;
					grey[1] += (double)green;
					grey[2] += (double)blue;
					greys++;
				}
			}
			int32_t cell_x = (int32_t)x;
			int32_t cell_y = (int32_t)y;
			cell_x = cell_x < 0 ? 0 : cell_x >= EARTH_GRID_CELLS ? EARTH_GRID_CELLS - 1 : cell_x;
			cell_y = cell_y < 0 ? 0 : cell_y >= EARTH_GRID_CELLS ? EARTH_GRID_CELLS - 1 : cell_y;
			const uint32_t cell = (uint32_t)cell_y * EARTH_GRID_CELLS + (uint32_t)cell_x;
			if (lumpy[cell] < 0.5f || tall[cell] > 0.5f || vertex[3] >= 2.0f || over_m < LUMP_VERTEX_LEAST_M ||
				over_m > LUMP_MOST_M || (part->leafy && part->leafy[i] >= LUMP_LEAFY_MOST))
				continue;
			float edge = x < y ? x : y;
			edge = (float)EARTH_GRID_CELLS - x < edge ? (float)EARTH_GRID_CELLS - x : edge;
			edge = (float)EARTH_GRID_CELLS - y < edge ? (float)EARTH_GRID_CELLS - y : edge;
			edge = fminf(fmaxf(edge / LUMP_EDGE_CELLS, 0.0f), 1.0f);
			uint32_t level = (uint32_t)(over_m * edge / (float)EARTH_LUMP_STEP_M + 0.5f);
			level = level > EARTH_LUMP_LEVELS ? EARTH_LUMP_LEVELS : level;
			vertex[4] += 2.0f * (float)level;
			lumps->vertices += level > 0;
		}
	}
	if (greys >= 8) {
		lumps->has_grey = true;
		for (uint32_t axis = 0; axis < 3; axis++)
			lumps->grey[axis] = (float)(grey[axis] / (double)greys / 255.0);
	}
	free(work);
}

// A vertex's level, which earth_foliage left in the whole twos of its first picture coordinate.
static uint32_t crown_level(const float *vertices, uint32_t vertex)
{
	return (uint32_t)(vertices[(size_t)vertex * EARTH_VERTEX_FLOATS + 3] * 0.5f);
}

void earth_crown_free(EarthCrown *crown)
{
	free(crown->vertices);
	free(crown->indices);
	memset(crown, 0, sizeof *crown);
}

bool earth_crown_make(const float *vertices, uint32_t vertex_count, const uint16_t *indices, uint32_t index_count,
	const double up[3], EarthCrown *crown)
{
	memset(crown, 0, sizeof *crown);
	uint32_t triangles = 0;
	for (uint32_t i = 0; i + 2 < index_count; i += 3)
		triangles += crown_level(vertices, indices[i]) > 0 && crown_level(vertices, indices[i + 1]) > 0 &&
			crown_level(vertices, indices[i + 2]) > 0;
	if (triangles == 0 || vertex_count > 0xFFFF)
		return false;
	triangles = triangles > EARTH_CROWN_TRIANGLES_MAX ? EARTH_CROWN_TRIANGLES_MAX : triangles;
	// The way out of the crown at a vertex is the sum of its triangles' own, each as large as the triangle. A step
	// between vertices is millionths of an Earth radius, whose products a float would lose: they are taken a
	// million times as long.
	static const float LONGER = 1e6f;
	float *const ways = calloc((size_t)vertex_count * 3, sizeof ways[0]);
	uint16_t *const places = malloc((size_t)vertex_count * sizeof places[0]);
	crown->indices = malloc((size_t)triangles * 3 * sizeof crown->indices[0]);
	if (!ways || !places || !crown->indices) {
		free(ways);
		free(places);
		earth_crown_free(crown);
		return false;
	}
	memset(places, 0xFF, (size_t)vertex_count * sizeof places[0]);
	// Which way round the part's triangles go: a mesh of the ground faces up, all in all, and if this one's
	// triangles say down they are wound the other way and every way out is turned about.
	double facing = 0.0;
	uint32_t taken = 0;
	for (uint32_t i = 0; i + 2 < index_count; i += 3) {
		const float *const a = vertices + (size_t)indices[i] * EARTH_VERTEX_FLOATS;
		const float *const b = vertices + (size_t)indices[i + 1] * EARTH_VERTEX_FLOATS;
		const float *const c = vertices + (size_t)indices[i + 2] * EARTH_VERTEX_FLOATS;
		const float ab[3] = { (b[0] - a[0]) * LONGER, (b[1] - a[1]) * LONGER, (b[2] - a[2]) * LONGER };
		const float ac[3] = { (c[0] - a[0]) * LONGER, (c[1] - a[1]) * LONGER, (c[2] - a[2]) * LONGER };
		const float way[3] = { ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2],
			ab[0] * ac[1] - ab[1] * ac[0] };
		facing += (double)way[0] * up[0] + (double)way[1] * up[1] + (double)way[2] * up[2];
		if (taken >= triangles || crown_level(vertices, indices[i]) == 0 ||
			crown_level(vertices, indices[i + 1]) == 0 || crown_level(vertices, indices[i + 2]) == 0)
			continue;
		for (uint32_t corner = 0; corner < 3; corner++) {
			const uint32_t vertex = indices[i + corner];
			ways[(size_t)vertex * 3 + 0] += way[0];
			ways[(size_t)vertex * 3 + 1] += way[1];
			ways[(size_t)vertex * 3 + 2] += way[2];
			if (places[vertex] == 0xFFFF)
				places[vertex] = (uint16_t)crown->vertex_count++;
			crown->indices[crown->index_count++] = places[vertex];
		}
		taken++;
	}
	crown->vertices = malloc((size_t)crown->vertex_count * EARTH_CROWN_FLOATS * sizeof crown->vertices[0]);
	if (!crown->vertices) {
		free(ways);
		free(places);
		earth_crown_free(crown);
		return false;
	}
	const float turn = facing < 0.0 ? -1.0f : 1.0f;
	for (uint32_t vertex = 0; vertex < vertex_count; vertex++) {
		if (places[vertex] == 0xFFFF)
			continue;
		const float *const from = vertices + (size_t)vertex * EARTH_VERTEX_FLOATS;
		float *const to = crown->vertices + (size_t)places[vertex] * EARTH_CROWN_FLOATS;
		memcpy(to, from, EARTH_VERTEX_FLOATS * sizeof to[0]);
		// Leaves stand out from a crown and a little up, as they reach for the light; where the triangles
		// about a vertex say nothing, up.
		float way[3] = { ways[(size_t)vertex * 3 + 0] * turn, ways[(size_t)vertex * 3 + 1] * turn,
			ways[(size_t)vertex * 3 + 2] * turn };
		float length = sqrtf(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
		for (uint32_t axis = 0; axis < 3; axis++)
			way[axis] = (length > 1e-12f ? way[axis] / length : 0.0f) + (float)up[axis] * CROWN_UPWARD;
		length = sqrtf(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
		for (uint32_t axis = 0; axis < 3; axis++)
			to[EARTH_VERTEX_FLOATS + axis] = length > 1e-6f ? way[axis] / length : (float)up[axis];
	}
	free(ways);
	free(places);
	return true;
}

// Pieces adrift (earth.h).
// A piece no longer, wider or higher than this may be adrift, metres: a shard, and not a bridge.
static const float ADRIFT_MOST_M = 14.0f;
// A piece touches what comes this near it, metres.
static const float ADRIFT_TOUCH_M = 0.3f;
// Vertices in one cell of this many to a metre are one vertex.
static const float ADRIFT_WELDS_PER_M = 200.0f;
// A piece this near the edge of what the mesh covers may go on in the next mesh, metres.
static const float ADRIFT_EDGE_M = 2.0f;
// A piece with this share of its vertices green is a tree's.
static const float ADRIFT_GREEN_SHARE = 0.35f;
static const uint8_t ADRIFT_LEAFY = 48;
enum {
	// A mesh with more vertices is left as it is.
	ADRIFT_VERTICES_MOST = 200000,
	// How many small pieces of a mesh are asked after, the rest kept, and the points each is known by.
	ADRIFT_ASKED_MOST = 256,
	ADRIFT_WORDS = ADRIFT_ASKED_MOST / 64,
	ADRIFT_POINTS = 160,
	// The cells across what the mesh covers, and across the bins the pieces asked after are found by.
	ADRIFT_COVER = 64,
	ADRIFT_BINS = 16,
	// A piece is kept by what it touches, that by what it touches, and so on this many times at the most.
	ADRIFT_ROUNDS = 6,
	// A mesh loses no more than one triangle in this many.
	ADRIFT_SHARE_MOST = 10,
};
// A piece with no triangle; one that is kept and that others are still to be held against; one that they
// have been held against; one found to touch in this round; and one asked after, adrift if it stays so.
enum { ADRIFT_EMPTY, ADRIFT_HOLDS, ADRIFT_HELD, ADRIFT_FRESH, ADRIFT_ASKED };

typedef struct {
	// Its box, metres east, north and up of the mesh's middle, and its triangles' area.
	float low[3];
	float high[3];
	float area;
	// How near counts as touching for it, metres: more where its points are further apart.
	float reach;
	float carry;
	uint32_t triangles;
	uint32_t vertices;
	uint32_t green;
	// Which of the pieces asked after it is, and how many points it has.
	uint32_t asked;
	uint32_t points;
	uint8_t state;
	bool small;
} AdriftPiece;

typedef struct {
	// Each vertex in metres east, north and up of the mesh's middle; the vertex it is one with, and that
	// one's, up to the piece's first; and its piece.
	float *at;
	uint32_t *parent;
	uint32_t *piece_of;
	// The vertices by their cells, each a vertex's number and one, or 0.
	uint32_t *table;
	uint32_t slots;
	AdriftPiece *pieces;
	float *points;
	// Which cells of what the mesh spans have any of its greater pieces over them.
	uint8_t cover[ADRIFT_COVER * ADRIFT_COVER];
	// The pieces asked after that reach into each bin, a bit each, and which piece each is.
	uint64_t bins[ADRIFT_BINS * ADRIFT_BINS][ADRIFT_WORDS];
	uint32_t asked_piece[ADRIFT_ASKED_MOST];
} AdriftWork;

static uint32_t adrift_first(uint32_t *parent, uint32_t i)
{
	while (parent[i] != i) {
		parent[i] = parent[parent[i]];
		i = parent[i];
	}
	return i;
}

static void adrift_join(uint32_t *parent, uint32_t a, uint32_t b)
{
	a = adrift_first(parent, a);
	b = adrift_first(parent, b);
	if (a < b)
		parent[b] = a;
	else if (b < a)
		parent[a] = b;
}

static float adrift_along(const float *vertex, const double axis[3])
{
	return (float)(((double)vertex[0] * axis[0] + (double)vertex[1] * axis[1] + (double)vertex[2] * axis[2]) *
		EARTH_RADIUS_M);
}

static void adrift_cell(const float *at, int32_t cell[3])
{
	for (uint32_t k = 0; k < 3; k++)
		cell[k] = (int32_t)lroundf(at[k] * ADRIFT_WELDS_PER_M);
}

// A triangle's corners, by where its first index is in its part. False for one that names a vertex the part
// hasn't.
static bool adrift_corners(const EarthAdriftPart *part, uint32_t first, uint32_t i, const float *at,
	const float *corners[3])
{
	for (uint32_t k = 0; k < 3; k++) {
		if (part->indices[i + k] >= part->vertex_count)
			return false;
		corners[k] = at + (size_t)(first + part->indices[i + k]) * 3;
	}
	return true;
}

static float adrift_dot(const float a[3], const float b[3])
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static float adrift_area(const float *a, const float *b, const float *c)
{
	const float ab[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
	const float ac[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
	const float across[3] = { ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2],
		ab[0] * ac[1] - ab[1] * ac[0] };
	return 0.5f * sqrtf(adrift_dot(across, across));
}

// How far a point is from the nearest of a triangle, squared.
static float adrift_away_squared(const float *p, const float *a, const float *b, const float *c)
{
	float ab[3];
	float ac[3];
	float ap[3];
	float bp[3];
	float cp[3];
	for (uint32_t k = 0; k < 3; k++) {
		ab[k] = b[k] - a[k];
		ac[k] = c[k] - a[k];
		ap[k] = p[k] - a[k];
		bp[k] = p[k] - b[k];
		cp[k] = p[k] - c[k];
	}
	const float d1 = adrift_dot(ab, ap);
	const float d2 = adrift_dot(ac, ap);
	const float d3 = adrift_dot(ab, bp);
	const float d4 = adrift_dot(ac, bp);
	const float d5 = adrift_dot(ab, cp);
	const float d6 = adrift_dot(ac, cp);
	// Nearest a corner.
	if (d1 <= 0.0f && d2 <= 0.0f)
		return adrift_dot(ap, ap);
	if (d3 >= 0.0f && d4 <= d3)
		return adrift_dot(bp, bp);
	if (d6 >= 0.0f && d5 <= d6)
		return adrift_dot(cp, cp);
	// Else nearest a side or the face: how far along ab and along ac the nearest of it is.
	const float vc = d1 * d4 - d3 * d2;
	const float vb = d5 * d2 - d1 * d6;
	const float va = d3 * d6 - d5 * d4;
	float along_ab = 0.0f;
	float along_ac = 0.0f;
	if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
		along_ab = d1 - d3 > 0.0f ? d1 / (d1 - d3) : 0.0f;
	} else if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
		along_ac = d2 - d6 > 0.0f ? d2 / (d2 - d6) : 0.0f;
	} else if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) {
		along_ac = (d4 - d3) + (d5 - d6) > 0.0f ? (d4 - d3) / ((d4 - d3) + (d5 - d6)) : 0.0f;
		along_ab = 1.0f - along_ac;
	} else {
		const float sum = va + vb + vc;
		// A triangle with no area is its first corner.
		if (sum <= 0.0f)
			return adrift_dot(ap, ap);
		along_ab = vb / sum;
		along_ac = vc / sum;
	}
	float away = 0.0f;
	for (uint32_t k = 0; k < 3; k++) {
		const float off = ap[k] - ab[k] * along_ab - ac[k] * along_ac;
		away += off * off;
	}
	return away;
}

// Marks the cells of the cover that a triangle is over, its corners given in cells: those its corners are
// in, and those whose middles it holds.
static void adrift_cover(uint8_t *cover, const float x[3], const float y[3])
{
	float least[2] = { 1e30f, 1e30f };
	float most[2] = { -1e30f, -1e30f };
	for (uint32_t corner = 0; corner < 3; corner++) {
		least[0] = x[corner] < least[0] ? x[corner] : least[0];
		least[1] = y[corner] < least[1] ? y[corner] : least[1];
		most[0] = x[corner] > most[0] ? x[corner] : most[0];
		most[1] = y[corner] > most[1] ? y[corner] : most[1];
		int32_t cell_x = (int32_t)x[corner];
		int32_t cell_y = (int32_t)y[corner];
		cell_x = cell_x < 0 ? 0 : cell_x >= ADRIFT_COVER ? ADRIFT_COVER - 1 : cell_x;
		cell_y = cell_y < 0 ? 0 : cell_y >= ADRIFT_COVER ? ADRIFT_COVER - 1 : cell_y;
		cover[cell_y * ADRIFT_COVER + cell_x] = 1;
	}
	const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
	if (fabsf(area) < 1e-6f)
		return;
	int32_t first_x = (int32_t)ceilf(least[0] - 0.5f);
	int32_t first_y = (int32_t)ceilf(least[1] - 0.5f);
	int32_t last_x = (int32_t)floorf(most[0] - 0.5f);
	int32_t last_y = (int32_t)floorf(most[1] - 0.5f);
	first_x = first_x < 0 ? 0 : first_x;
	first_y = first_y < 0 ? 0 : first_y;
	last_x = last_x >= ADRIFT_COVER ? ADRIFT_COVER - 1 : last_x;
	last_y = last_y >= ADRIFT_COVER ? ADRIFT_COVER - 1 : last_y;
	for (int32_t cell_y = first_y; cell_y <= last_y; cell_y++) {
		for (int32_t cell_x = first_x; cell_x <= last_x; cell_x++) {
			const float px = (float)cell_x + 0.5f;
			const float py = (float)cell_y + 0.5f;
			const float w0 = ((x[1] - px) * (y[2] - py) - (x[2] - px) * (y[1] - py)) / area;
			const float w1 = ((x[2] - px) * (y[0] - py) - (x[0] - px) * (y[2] - py)) / area;
			if (w0 >= -1e-4f && w1 >= -1e-4f && 1.0f - w0 - w1 >= -1e-4f)
				cover[cell_y * ADRIFT_COVER + cell_x] = 1;
		}
	}
}

static int32_t adrift_bin(float metres, float low, float per)
{
	const int32_t bin = (int32_t)floorf((metres - low) * per);
	return bin < 0 ? 0 : bin >= ADRIFT_BINS ? ADRIFT_BINS - 1 : bin;
}

// The whole of earth_adrift but for the memory, which `work` has, its `pieces` and `points` as they are
// taken here.
static bool adrift_look(AdriftWork *work, const double origin[3], double radius, EarthAdriftPart *parts,
	uint32_t part_count, const uint32_t first[EARTH_PARTS_MAX], uint32_t vertex_count, EarthAdrift *found)
{
	// The mesh's own east, north and up, as its grid has them.
	const double up[3] = { origin[0] / radius, origin[1] / radius, origin[2] / radius };
	const double level = sqrt(up[0] * up[0] + up[2] * up[2]);
	const double east[3] = { level > 1e-9 ? up[2] / level : 1.0, 0.0, level > 1e-9 ? -up[0] / level : 0.0 };
	const double north[3] = { up[1] * east[2] - up[2] * east[1], up[2] * east[0] - up[0] * east[2],
		up[0] * east[1] - up[1] * east[0] };
	float *const at = work->at;
	uint32_t *const parent = work->parent;
	uint32_t *const piece_of = work->piece_of;

	// Each vertex's place, and the vertices of one place made one.
	float low[2] = { 1e30f, 1e30f };
	float high[2] = { -1e30f, -1e30f };
	for (uint32_t p = 0; p < part_count; p++) {
		for (uint32_t i = 0; i < parts[p].vertex_count; i++) {
			const float *const vertex = parts[p].vertices + (size_t)i * EARTH_VERTEX_FLOATS;
			const uint32_t v = first[p] + i;
			float *const here = at + (size_t)v * 3;
			here[0] = adrift_along(vertex, east);
			here[1] = adrift_along(vertex, north);
			here[2] = adrift_along(vertex, up);
			for (uint32_t axis = 0; axis < 2; axis++) {
				low[axis] = here[axis] < low[axis] ? here[axis] : low[axis];
				high[axis] = here[axis] > high[axis] ? here[axis] : high[axis];
			}
			parent[v] = v;
			int32_t cell[3];
			adrift_cell(here, cell);
			uint32_t slot = ((uint32_t)cell[0] * 73856093u ^ (uint32_t)cell[1] * 19349663u ^
				(uint32_t)cell[2] * 83492791u) & (work->slots - 1);
			for (;;) {
				if (work->table[slot] == 0) {
					work->table[slot] = v + 1;
					break;
				}
				int32_t other[3];
				adrift_cell(at + (size_t)(work->table[slot] - 1) * 3, other);
				if (other[0] == cell[0] && other[1] == cell[1] && other[2] == cell[2]) {
					adrift_join(parent, v, work->table[slot] - 1);
					break;
				}
				slot = (slot + 1) & (work->slots - 1);
			}
		}
	}
	if (high[0] - low[0] < 1.0f || high[1] - low[1] < 1.0f)
		return false;
	// The corners of a triangle are of one piece.
	for (uint32_t p = 0; p < part_count; p++) {
		const EarthAdriftPart *const part = &parts[p];
		for (uint32_t i = 0; i + 2 < part->index_count; i += 3) {
			if (part->indices[i] >= part->vertex_count || part->indices[i + 1] >= part->vertex_count ||
				part->indices[i + 2] >= part->vertex_count)
				continue;
			adrift_join(parent, first[p] + part->indices[i], first[p] + part->indices[i + 1]);
			adrift_join(parent, first[p] + part->indices[i], first[p] + part->indices[i + 2]);
		}
	}
	uint32_t piece_count = 0;
	for (uint32_t v = 0; v < vertex_count; v++) {
		if (adrift_first(parent, v) == v)
			piece_of[v] = piece_count++;
	}
	for (uint32_t v = 0; v < vertex_count; v++)
		piece_of[v] = piece_of[adrift_first(parent, v)];

	// Each piece's box, its triangles and how green it is.
	AdriftPiece *const pieces = calloc(piece_count, sizeof pieces[0]);
	work->pieces = pieces;
	if (!pieces)
		return false;
	for (uint32_t i = 0; i < piece_count; i++) {
		for (uint32_t k = 0; k < 3; k++) {
			pieces[i].low[k] = 1e30f;
			pieces[i].high[k] = -1e30f;
		}
	}
	for (uint32_t p = 0; p < part_count; p++) {
		for (uint32_t i = 0; i < parts[p].vertex_count; i++) {
			const float *const here = at + (size_t)(first[p] + i) * 3;
			AdriftPiece *const piece = &pieces[piece_of[first[p] + i]];
			for (uint32_t k = 0; k < 3; k++) {
				piece->low[k] = here[k] < piece->low[k] ? here[k] : piece->low[k];
				piece->high[k] = here[k] > piece->high[k] ? here[k] : piece->high[k];
			}
			piece->vertices++;
			piece->green += parts[p].leafy && parts[p].leafy[i] >= ADRIFT_LEAFY;
		}
	}
	for (uint32_t p = 0; p < part_count; p++) {
		for (uint32_t i = 0; i + 2 < parts[p].index_count; i += 3) {
			const float *corners[3];
			if (!adrift_corners(&parts[p], first[p], i, at, corners))
				continue;
			AdriftPiece *const piece = &pieces[piece_of[first[p] + parts[p].indices[i]]];
			piece->triangles++;
			piece->area += adrift_area(corners[0], corners[1], corners[2]);
		}
	}
	uint32_t greatest = 0;
	for (uint32_t i = 1; i < piece_count; i++)
		greatest = pieces[i].triangles > pieces[greatest].triangles ? i : greatest;
	for (uint32_t i = 0; i < piece_count; i++) {
		AdriftPiece *const piece = &pieces[i];
		if (piece->triangles == 0)
			continue;
		float longest = 0.0f;
		for (uint32_t k = 0; k < 3; k++)
			longest = fmaxf(longest, piece->high[k] - piece->low[k]);
		piece->state = ADRIFT_HOLDS;
		piece->small = i != greatest && longest <= ADRIFT_MOST_M;
		found->pieces++;
		found->small += piece->small;
	}
	if (found->small == 0)
		return true;

	// What the greater pieces cover, seen from above.
	const float cells_per[2] = { (float)ADRIFT_COVER / (high[0] - low[0]), (float)ADRIFT_COVER / (high[1] - low[1]) };
	for (uint32_t p = 0; p < part_count; p++) {
		for (uint32_t i = 0; i + 2 < parts[p].index_count; i += 3) {
			const float *corners[3];
			if (!adrift_corners(&parts[p], first[p], i, at, corners) ||
				pieces[piece_of[first[p] + parts[p].indices[i]]].small)
				continue;
			float x[3];
			float y[3];
			for (uint32_t k = 0; k < 3; k++) {
				x[k] = (corners[k][0] - low[0]) * cells_per[0];
				y[k] = (corners[k][1] - low[1]) * cells_per[1];
			}
			adrift_cover(work->cover, x, y);
		}
	}
	// Which of the small pieces are asked after: not one at the edge of that, nor a green one.
	uint32_t asked = 0;
	for (uint32_t i = 0; i < piece_count; i++) {
		AdriftPiece *const piece = &pieces[i];
		if (!piece->small)
			continue;
		const int32_t first_x = (int32_t)floorf((piece->low[0] - ADRIFT_EDGE_M - low[0]) * cells_per[0]);
		const int32_t first_y = (int32_t)floorf((piece->low[1] - ADRIFT_EDGE_M - low[1]) * cells_per[1]);
		const int32_t last_x = (int32_t)floorf((piece->high[0] + ADRIFT_EDGE_M - low[0]) * cells_per[0]);
		const int32_t last_y = (int32_t)floorf((piece->high[1] + ADRIFT_EDGE_M - low[1]) * cells_per[1]);
		bool at_edge = first_x < 0 || first_y < 0 || last_x >= ADRIFT_COVER || last_y >= ADRIFT_COVER;
		for (int32_t cell_y = first_y; cell_y <= last_y && !at_edge; cell_y++) {
			for (int32_t cell_x = first_x; cell_x <= last_x && !at_edge; cell_x++)
				at_edge = work->cover[cell_y * ADRIFT_COVER + cell_x] == 0;
		}
		if (at_edge) {
			found->at_edge++;
		} else if ((float)piece->green >= ADRIFT_GREEN_SHARE * (float)piece->vertices) {
			found->green++;
		} else if (asked < ADRIFT_ASKED_MOST) {
			piece->state = ADRIFT_ASKED;
			piece->asked = asked;
			// A piece of greater area has its points further apart, and is taken to touch from further off.
			piece->reach = fmaxf(ADRIFT_TOUCH_M, 0.8f * sqrtf(piece->area / (float)ADRIFT_POINTS));
			piece->carry = 0.999f;
			work->asked_piece[asked++] = i;
		}
	}
	if (asked == 0)
		return true;

	// Each of those is known by points spread over its triangles, a triangle of more area having more.
	float *const points = malloc((size_t)asked * ADRIFT_POINTS * 3 * sizeof points[0]);
	work->points = points;
	if (!points)
		return false;
	for (uint32_t p = 0; p < part_count; p++) {
		for (uint32_t i = 0; i + 2 < parts[p].index_count; i += 3) {
			const float *corners[3];
			if (!adrift_corners(&parts[p], first[p], i, at, corners))
				continue;
			AdriftPiece *const piece = &pieces[piece_of[first[p] + parts[p].indices[i]]];
			if (piece->state != ADRIFT_ASKED)
				continue;
			piece->carry += piece->area > 0.0f ?
				adrift_area(corners[0], corners[1], corners[2]) / piece->area * (float)ADRIFT_POINTS : 1.0f;
			for (; piece->carry >= 1.0f && piece->points < ADRIFT_POINTS; piece->carry -= 1.0f, piece->points++) {
				// A point after another lands far from it on the triangle, by two numbers with no common measure.
				float s = (float)piece->points * 0.7548777f;
				float t = (float)piece->points * 0.5698403f;
				s -= floorf(s);
				t -= floorf(t);
				if (s + t > 1.0f) {
					s = 1.0f - s;
					t = 1.0f - t;
				}
				float *const point = points + ((size_t)piece->asked * ADRIFT_POINTS + piece->points) * 3;
				for (uint32_t k = 0; k < 3; k++)
					point[k] = corners[0][k] + (corners[1][k] - corners[0][k]) * s + (corners[2][k] - corners[0][k]) * t;
			}
		}
	}
	// And is found by the bins its box reaches into, with how near it touches.
	const float bins_per[2] = { (float)ADRIFT_BINS / (high[0] - low[0]), (float)ADRIFT_BINS / (high[1] - low[1]) };
	for (uint32_t n = 0; n < asked; n++) {
		const AdriftPiece *const piece = &pieces[work->asked_piece[n]];
		const int32_t last_x = adrift_bin(piece->high[0] + piece->reach, low[0], bins_per[0]);
		const int32_t last_y = adrift_bin(piece->high[1] + piece->reach, low[1], bins_per[1]);
		for (int32_t y = adrift_bin(piece->low[1] - piece->reach, low[1], bins_per[1]); y <= last_y; y++) {
			for (int32_t x = adrift_bin(piece->low[0] - piece->reach, low[0], bins_per[0]); x <= last_x; x++)
				work->bins[y * ADRIFT_BINS + x][n / 64] |= (uint64_t)1 << (n % 64);
		}
	}

	// A piece that comes near a triangle of what is kept is kept, and the next round's pieces are held
	// against it in turn.
	uint32_t left = asked;
	for (uint32_t turn = 0; turn < ADRIFT_ROUNDS && left > 0; turn++) {
		bool any = false;
		for (uint32_t p = 0; p < part_count; p++) {
			for (uint32_t i = 0; i + 2 < parts[p].index_count && left > 0; i += 3) {
				const float *corners[3];
				if (!adrift_corners(&parts[p], first[p], i, at, corners) ||
					pieces[piece_of[first[p] + parts[p].indices[i]]].state != ADRIFT_HOLDS)
					continue;
				float least[3];
				float most[3];
				for (uint32_t k = 0; k < 3; k++) {
					least[k] = fminf(fminf(corners[0][k], corners[1][k]), corners[2][k]);
					most[k] = fmaxf(fmaxf(corners[0][k], corners[1][k]), corners[2][k]);
				}
				uint64_t near[ADRIFT_WORDS] = { 0 };
				const int32_t last_x = adrift_bin(most[0], low[0], bins_per[0]);
				const int32_t last_y = adrift_bin(most[1], low[1], bins_per[1]);
				for (int32_t y = adrift_bin(least[1], low[1], bins_per[1]); y <= last_y; y++) {
					for (int32_t x = adrift_bin(least[0], low[0], bins_per[0]); x <= last_x; x++) {
						for (uint32_t word = 0; word < ADRIFT_WORDS; word++)
							near[word] |= work->bins[y * ADRIFT_BINS + x][word];
					}
				}
				for (uint32_t n = 0; n < asked; n++) {
					// Most triangles have no piece near them, and are done with at a glance.
					if (near[n / 64] == 0) {
						n |= 63;
						continue;
					}
					AdriftPiece *const piece = &pieces[work->asked_piece[n]];
					if ((near[n / 64] & ((uint64_t)1 << (n % 64))) == 0 || piece->state != ADRIFT_ASKED)
						continue;
					bool apart = false;
					for (uint32_t k = 0; k < 3; k++)
						apart = apart || least[k] > piece->high[k] + piece->reach ||
							most[k] < piece->low[k] - piece->reach;
					if (apart)
						continue;
					const float *point = points + (size_t)piece->asked * ADRIFT_POINTS * 3;
					for (uint32_t m = 0; m < piece->points; m++, point += 3) {
						if (adrift_away_squared(point, corners[0], corners[1], corners[2]) > piece->reach * piece->reach)
							continue;
						piece->state = ADRIFT_FRESH;
						found->touching++;
						left--;
						any = true;
						break;
					}
				}
			}
		}
		for (uint32_t i = 0; i < piece_count; i++)
			pieces[i].state = pieces[i].state == ADRIFT_HOLDS ? ADRIFT_HELD
				: pieces[i].state == ADRIFT_FRESH ? ADRIFT_HOLDS : pieces[i].state;
		if (!any)
			break;
	}

	// What is still asked after is adrift, and its triangles go, but for a part's that would have none left.
	uint32_t gone[EARTH_PARTS_MAX] = { 0 };
	uint32_t gone_all = 0;
	uint32_t triangles = 0;
	for (uint32_t i = 0; i < piece_count; i++)
		found->adrift += pieces[i].state == ADRIFT_ASKED;
	for (uint32_t p = 0; p < part_count && found->adrift > 0; p++) {
		const EarthAdriftPart *const part = &parts[p];
		for (uint32_t i = 0; i + 2 < part->index_count; i += 3)
			gone[p] += part->indices[i] < part->vertex_count &&
				pieces[piece_of[first[p] + part->indices[i]]].state == ADRIFT_ASKED;
		gone[p] = gone[p] == part->index_count / 3 ? 0 : gone[p];
		gone_all += gone[p];
		triangles += part->index_count / 3;
	}
	// A mesh that would lose more than this share of itself isn't what this takes a mesh for, ground in
	// one piece with a few loose ends, and is left whole.
	if (gone_all * ADRIFT_SHARE_MOST > triangles) {
		found->spared = true;
		found->adrift = 0;
		return true;
	}
	for (uint32_t p = 0; p < part_count; p++) {
		EarthAdriftPart *const part = &parts[p];
		if (gone[p] == 0)
			continue;
		uint32_t kept = 0;
		for (uint32_t i = 0; i + 2 < part->index_count; i += 3) {
			if (part->indices[i] < part->vertex_count &&
				pieces[piece_of[first[p] + part->indices[i]]].state == ADRIFT_ASKED)
				continue;
			part->indices[kept] = part->indices[i];
			part->indices[kept + 1] = part->indices[i + 1];
			part->indices[kept + 2] = part->indices[i + 2];
			kept += 3;
		}
		part->index_count = kept;
		found->triangles += gone[p];
	}
	return true;
}

bool earth_adrift(const double origin[3], EarthAdriftPart *parts, uint32_t part_count, EarthAdrift *found)
{
	memset(found, 0, sizeof *found);
	const double radius = sqrt(origin[0] * origin[0] + origin[1] * origin[1] + origin[2] * origin[2]);
	if (part_count == 0 || part_count > EARTH_PARTS_MAX || radius <= 0.0)
		return false;
	uint32_t first[EARTH_PARTS_MAX] = { 0 };
	uint32_t vertex_count = 0;
	uint32_t index_count = 0;
	for (uint32_t p = 0; p < part_count; p++) {
		first[p] = vertex_count;
		vertex_count += parts[p].vertex_count;
		index_count += parts[p].index_count;
	}
	if (vertex_count == 0 || vertex_count > ADRIFT_VERTICES_MOST || index_count < 6)
		return false;
	AdriftWork *const work = calloc(1, sizeof *work);
	if (!work)
		return false;
	work->slots = 64;
	while (work->slots < vertex_count * 2)
		work->slots *= 2;
	work->at = malloc((size_t)vertex_count * 3 * sizeof work->at[0]);
	work->parent = malloc((size_t)vertex_count * sizeof work->parent[0]);
	work->piece_of = malloc((size_t)vertex_count * sizeof work->piece_of[0]);
	work->table = calloc(work->slots, sizeof work->table[0]);
	const bool looked = work->at && work->parent && work->piece_of && work->table &&
		adrift_look(work, origin, radius, parts, part_count, first, vertex_count, found);
	free(work->points);
	free(work->pieces);
	free(work->table);
	free(work->piece_of);
	free(work->parent);
	free(work->at);
	free(work);
	return looked;
}
