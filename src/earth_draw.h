// Google's Photorealistic 3D Tiles on the GPU: the tree of tiles as it grows, the meshes held, each with its
// pictures, in memory of their own, which of them a frame draws, and the files it asks src/earth_loader.c for.
// What the view hasn't looked at for longest gives its memory to what arrives.
#ifndef APP_EARTH_DRAW_H
#define APP_EARTH_DRAW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "camera.h"
#include "earth.h"
#include "earth_loader.h"
#include "minimap.h"
#include "vecmath.h"
#include "xsdk/gpu.h"

enum {
	// The meshes held at once, and the blocks their memory comes in.
	EARTH_HELD_MAX = 4096,
	EARTH_CHUNKS_MAX = 18,
	// Whose the meshes' pictures are: so many names, each so long with its end.
	EARTH_OWNERS_MAX = 32,
	EARTH_OWNER_MAX = 64,
};

typedef struct {
	uint32_t vertex_address;
	uint32_t vertex_bytes;
	uint32_t index_address;
	uint32_t index_count;
	// Its crowns again, for the leaves (earth.h, EarthCrown): their vertices, then their indices.
	uint32_t crown_address;
	uint32_t crown_bytes;
	uint32_t crown_index_address;
	uint32_t crown_index_count;
	XsdkTexture picture;
} EarthHeldPart;

// A mesh on the GPU.
typedef struct {
	// The tile it is of, or EARTH_NONE for none.
	uint32_t node;
	// The last frame that drew it, and, once it is to go, the frame that said so: its memory is another's only
	// when no frame queued still draws it.
	uint32_t last_frame;
	uint32_t dying_frame;
	bool dying;
	// A tile of a whole region stays: it is small, and without it a view of somewhere new would have holes.
	bool pinned;
	// How many times finer it is than any view from where the eye was could want, as last worked out: over 2,
	// it is the first to go for another's room.
	float surplus;
	// Its memory: so many units from the first.
	uint32_t first_unit;
	uint32_t unit_count;
	double origin[3];
	float mean_radius;
	float highest;
	// How far from its middle its vertices reach, and its heights as a grid, from malloc, or NULL for a mesh too
	// coarse to drive on.
	float reach;
	EarthGrid *grid;
	uint32_t part_count;
	uint32_t triangles;
	// How many triangles its crowns have, which its leaves are drawn of.
	uint32_t crown_triangles;
	// How many of its vertices stand on the ground as a low lump (earth_lumps), and the grey of its plain
	// ground, which such a lump is painted where it is pressed down onto a road.
	uint32_t lumps;
	float grey[3];
	// The roads that lie over it, if a car is near (minimap.h): made of the window of roads numbered so.
	bool roadway_known;
	uint32_t roadway_number;
	MinimapRoadway roadway;
	// Whose its pictures are: a bit for each of the names it gave.
	uint32_t owners;
	EarthHeldPart parts[EARTH_PARTS_MAX];
} EarthHeld;

typedef struct {
	bool ready;
	XsdkShader vertex;
	XsdkShader pixel;
	XsdkSamplerState sampler;
	// The pictures a level blurrier (earth.frag), and the leaves' shaders, if they were made.
	XsdkSamplerState soft_sampler;
	XsdkShader leaf_vertex;
	XsdkShader leaf_pixel;
	bool leaves_ready;
	// The picture of leaves they are drawn with (leaves.h), and its sampler, which repeats it.
	XsdkTexture leaves_picture;
	XsdkSamplerState leaves_sampler;
	// earth.vert and the road besides (earth_road.vert), for the meshes about a car, if it was made.
	XsdkShader road_vertex;
	bool road_ready;
	XsdkDepthStencilState depth_on;
	XsdkDepthStencilState depth_off;
	XsdkBlendState opaque;
	// The meshes' memory, in units of 4 KB, and whose each unit is: a mesh's place and one, or 0 for nobody's.
	volatile uint32_t *chunks[EARTH_CHUNKS_MAX];
	uint32_t chunk_count;
	uint16_t *unit_owner;
	uint32_t units;
	uint32_t units_taken;
	// The tree of tiles, the first tile set as it arrived, to start the tree again from, and the tree's number,
	// which every start changes.
	EarthTree tree;
	EarthTree root;
	bool has_root;
	uint32_t generation;
	// Where each tile is after the tree forgot some, and the frame it last looked for some to forget.
	uint32_t *remap;
	uint32_t prune_frame;
	EarthHeld *held;
	uint32_t held_count;
	// The frame's tiles.
	EarthChosen chosen;
	// The view they were chosen for, which says what of the meshes held the eye's place has no use for; and
	// which of the meshes is weighed next.
	EarthView view;
	bool has_view;
	uint32_t weigh_at;
	// What has arrived and waits for memory.
	EarthLoaded arrived;
	bool arrival_waits;
	uint32_t arrival_frames;
	// How many pixels a tile may be wrong by: more while the view asks for more than can be held or drawn.
	float most_error;
	// The frame's tiles covered all of the Earth in view once, and so the tiles are what is drawn.
	bool shown;
	uint32_t frame;
	// Counts since the start, and of the last frame drawn.
	uint32_t meshes_taken;
	uint32_t sets_taken;
	uint32_t dropped;
	uint32_t evicted;
	// Of those given up, how many the eye's place had no use for; and of the tiles last drawn, how many stood
	// in for finer ones.
	uint32_t evicted_surplus;
	uint32_t standing_drawn;
	uint32_t drops_logged;
	// How many frames running a view with room for the finest tiles has asked for coarser, and the most that was.
	uint32_t coarse_frames;
	uint32_t coarse_most;
	uint32_t prunes;
	uint32_t pruned;
	uint32_t restarts;
	uint32_t units_most;
	uint32_t held_most;
	float slowest_take_ms;
	uint32_t tiles_drawn;
	uint32_t triangles_drawn;
	uint32_t tiles_most;
	uint32_t triangles_most;
	uint32_t finest_most;
	uint32_t frames_drawn;
	// The names the meshes have given for whose their pictures are, and how many of the tiles last drawn gave each.
	char owners[EARTH_OWNERS_MAX][EARTH_OWNER_MAX];
	uint32_t owner_count;
	uint32_t owner_tiles[EARTH_OWNERS_MAX];
	// The little map's ground (earth_draw_map): the tiles and triangles its last frame drew, the most a
	// frame has, and the frames that drew any.
	uint32_t map_tiles;
	uint32_t map_triangles;
	uint32_t map_tiles_most;
	uint32_t map_triangles_most;
	uint32_t map_frames;
	// The meshes taken that have a tree's crown in them, and the vertices of those that sway.
	uint32_t leafy_meshes;
	uint32_t leafy_vertices;
	// The triangles of crowns in the meshes taken; and of the leaves (earth_draw_leaves): the meshes and the
	// triangles the last frame drew, every layer counted, the most a frame has, and the frames that drew any.
	uint32_t crown_triangles;
	uint32_t leaf_meshes;
	uint32_t leaf_triangles;
	uint32_t leaf_triangles_most;
	uint32_t leaf_frames;
	// The meshes taken that have a lump on their ground, and the vertices of those; and of the meshes
	// drawn with the road known (earth_road.vert): how many the last frame drew, the most a frame has,
	// the frames that drew any, and the most vertices that went down onto a road in a frame's meshes.
	// The meshes looked at for pieces that hang in the air (earth_adrift), those with any, the pieces and
	// triangles left out, the small pieces kept as they touch something, are at a mesh's edge or are green,
	// and how long all the looking took, seconds.
	uint32_t adrift_looked;
	uint32_t adrift_meshes;
	uint32_t adrift_pieces;
	uint32_t adrift_triangles;
	uint32_t adrift_touching;
	uint32_t adrift_at_edge;
	uint32_t adrift_green;
	uint32_t adrift_spared;
	float adrift_s;
	uint32_t lump_meshes;
	uint32_t lump_vertices;
	uint32_t road_meshes;
	uint32_t road_meshes_most;
	uint32_t road_frames;
	uint32_t road_lumps_most;
} EarthDraw;

// The ground's grain from close by (earth.frag): how long a repeat of it is and the distance it is gone by, in
// metres; the same for the fine grain, as a share of the repeat; and how strong both are.
#define EARTH_GRAIN_REPEAT_M 10.0
#define EARTH_GRAIN_GONE_M 300.0
#define EARTH_GRAIN_FINER 6.0
#define EARTH_GRAIN_FINE_GONE_M 60.0
#define EARTH_GRAIN_STRENGTH 0.3
// The sea's glint on the photographs (earth.frag): the distance from the camera it is whole from, metres; it
// is gone at a quarter of that, as from close by what is dark and blue is as likely a shadow as water.
#define EARTH_GLINT_WHOLE_M 120000.0
// The trees' sway (earth.vert): how far a crown's top goes with the wind and how long a swing takes, and the
// same for the quicker, smaller swing across it. Metres and seconds.
#define EARTH_SWAY_M 0.18
#define EARTH_SWAY_SECONDS 4.3
#define EARTH_GUST_M 0.06
#define EARTH_GUST_SECONDS 1.9
// The leaves about a crown (leaf.vert, leaf.frag): how many layers of them; the distance from the camera
// they are whole within and the one they have thinned out to nothing by, metres; and how many times finer
// than the grain's repeat the noise is that says where a leaf is, and the noise of the clumps they come in.
enum { EARTH_LEAF_LAYERS = 3 };
#define EARTH_LEAVES_WHOLE_M 70.0
#define EARTH_LEAVES_GONE_M 150.0
#define EARTH_LEAF_FINER 9.0
#define EARTH_LEAF_CLUMP_FINER 3.0

// The roads are known to the meshes within this far of the car, metres, and so many meshes a frame have
// theirs worked out.
#define EARTH_ROADS_WITHIN_M 170.0
enum { EARTH_ROADWAYS_A_FRAME = 6 };

// What the meshes are lit with besides the sun: the clouds' map on a cube and its sampler, how dark their shadows
// are and how high the clouds stand (globe.frag takes the same).
typedef struct {
	const XsdkTexture *cover;
	const XsdkSamplerState *cover_sampler;
	float shadows;
	float shadow_height;
	// The noise the ground has as its grain from close by, its sampler, which repeats it, and its middle value.
	const XsdkTexture *grain;
	const XsdkSamplerState *grain_sampler;
	float grain_middle;
	// The seconds since the app started, which the trees sway by.
	float seconds;
	// How wide a pixel is, radians, which says how small the leaves' picture is to be read.
	float pixel;
	// The roads about the car, or NULL for none: the window of them, its number, the car's place from the
	// Earth's centre in Earth radii, and how far from it the meshes are told of their roads, Earth radii.
	const MinimapWindow *roads;
	uint32_t roads_number;
	double roads_about[3];
	float roads_within;
} EarthLook;

// Makes the shaders and takes the memory. Without either there are no tiles, and the reason is logged.
void earth_draw_create(EarthDraw *earth);
void earth_draw_destroy(EarthDraw *earth);
// Takes what has arrived, a little a frame, chooses the frame's tiles and asks for the files it lacks.
// height_pixels is the frame's.
void earth_draw_prepare(EarthDraw *earth, const Camera *camera, uint32_t frame, float height_pixels);
// Whether the tiles are what a frame shows: they have covered the Earth in view once, and there are some to draw.
bool earth_draw_shows(const EarthDraw *earth);
void earth_draw(EarthDraw *earth, const Camera *camera, Vec3 sun, const EarthLook *look);
// Draws the leaves about the crowns of the trees in the meshes earth_draw drew, near the camera: each
// crown's own triangles again, a few times over, each further out and with fewer leaves kept of it. After
// earth_draw, before anything that is to be hidden by a tree.
void earth_draw_leaves(EarthDraw *earth, const Camera *camera, Vec3 sun, const EarthLook *look);
// A little map's view of the ground (minimap.h), from straight above: the place at its middle, from the
// Earth's centre in Earth radii, as the tiles are drawn; which way is up on the map, clockwise from north;
// half the map's side, Earth radii; the square of the frame it is in, pixels from the top left; and the
// frame's size.
typedef struct {
	double place[3];
	float heading;
	float half;
	float x;
	float y;
	float side;
	float width;
	float height;
} EarthMapView;
// The most tiles and triangles the map's ground is drawn of.
enum { EARTH_MAP_TILES_MAX = 16, EARTH_MAP_TRIANGLES_MOST = 260000 };
// Draws the ground under the map into its square, of the tiles held: the photographs as they are by day,
// the coarsest that are sharp enough for the map, and nothing where none is held. The square's depth is to
// be the far plane's and its stencil 0, with the scissor at the square, which minimap_draw_under leaves.
// How many tiles it drew. After earth_draw_prepare.
uint32_t earth_draw_map(EarthDraw *earth, const EarthMapView *map, const EarthLook *look);
// How high the ground stands at a place, a unit vector from the Earth's centre, by the finest mesh held there:
// the average height of its vertices and the greatest, in Earth radii above the sphere. False where no mesh fine
// enough to stand on is held.
bool earth_draw_ground(const EarthDraw *earth, const double direction[3], float *height, float *highest);

// The meshes held that have their heights as a grid (earth.h) and reach within `reach` of a place, a unit
// vector from the Earth's centre, Earth radii: which of them, the finest grids first, as many as there is room
// for. Held, not only drawn: what is behind the camera is as much ground as what is before it. Good until
// the next earth_draw_prepare.
uint32_t earth_draw_near(const EarthDraw *earth, const double direction[3], float reach, uint16_t *found,
	uint32_t room);
// How high the finest of those meshes that has the place stands there: a roof or a tree's crown is ground as
// high as it stands. Earth radii above the sphere. False where none of them has it.
bool earth_draw_top(const EarthDraw *earth, const uint16_t *found, uint32_t count, const double direction[3],
	float *height);
// How many of the meshes held have their heights as a grid, each 5 KB from malloc.
uint32_t earth_draw_grids(const EarthDraw *earth);

// Whose the pictures of the tiles last drawn are, the names most of them gave first, as Google asks for them to
// be shown with its tiles. As many as fit.
void earth_draw_owners(const EarthDraw *earth, char *text, size_t room);

#endif
