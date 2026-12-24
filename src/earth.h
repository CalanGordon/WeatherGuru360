// The Earth as it was photographed: Google's Photorealistic 3D Tiles, the meshes of land, buildings and trees that
// Google Earth draws, each with its own picture, in a tree of tiles that sharpens toward the ground. No xsdk call
// in it: the tree as its tile sets describe it, which tiles a view shows and which it still wants, and a tile's
// mesh as its file holds it. src/earth_loader.c fetches both and src/earth_draw.c draws them.
//
// Google's tiles are in metres from the Earth's centre, on an Earth flattened at its poles: x through latitude 0,
// longitude 0, y through 90 east and z through the north pole. The app's Earth is a unit sphere (src/vecmath.h),
// so every place is turned to the app's axes, divided by the Earth's radius at the equator, and stretched along
// the poles' axis by as much as the Earth is flattened: that lays the flattened Earth's surface on the sphere,
// and no shape on it is changed by more than a third of a percent.
#ifndef APP_EARTH_H
#define APP_EARTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define EARTH_RADIUS_M 6378137.0
#define EARTH_POLAR_RADIUS_M 6356752.314245

enum {
	EARTH_NONE = 0xFFFFFFFFu,
	// The tiles the app's tree holds at most, and the bytes of their files' names: a flight over a city reads
	// fifty thousand a minute, at 195 bytes of name each, and a tree that nears full forgets the tile sets no
	// view has gone under for a while (earth_tree_prune). A tile set by itself has up to 1,500.
	EARTH_NODES_MAX = 120000,
	EARTH_NAMES_BYTES = 24 * 1024 * 1024,
	EARTH_SET_NODES_MAX = 4096,
	EARTH_SET_NAMES_BYTES = 1024 * 1024,
	EARTH_URI_MAX = 512,
	// A mesh's parts, each with a picture of its own.
	EARTH_PARTS_MAX = 8,
	EARTH_DRAWN_MAX = 640,
	EARTH_WANTS_MAX = 24,
	// The tiles a view passes through on its way to finer ones, which the caller keeps as it keeps those drawn.
	EARTH_PASSED_MAX = 512,
	// What a tile writes to the frame's stencil (EarthChosen): so many kinds of ground that stand apart, and
	// so many tiles standing in, one behind another, in each.
	EARTH_MARK_KINDS = 15,
	EARTH_MARK_DEEP = 14,
	EARTH_COPYRIGHT_MAX = 128,
	EARTH_WHY_MAX = 96,
	// What a vertex is for the GPU: where it is from its mesh's own place, three floats, and where in its picture,
	// two.
	EARTH_VERTEX_FLOATS = 5,
};

// What a tile's file is: nothing, a mesh, or a tile set of the tiles under it.
enum {
	EARTH_CONTENT_NONE,
	EARTH_CONTENT_MESH,
	EARTH_CONTENT_TILESET,
};

// Whether a tile's file is here: not yet, here, or not to be had for now.
enum {
	EARTH_WAITING,
	EARTH_HELD,
	EARTH_FAILED,
};

typedef struct {
	// The box that holds all of the tile: its middle and three half edges, in the app's axes and Earth radii.
	double centre[3];
	float axes[3][3];
	// Of the sphere about the middle that holds the box.
	float radius;
	// How far the tile's mesh is from the truth, Earth radii: what a view weighs against its distance.
	float error;
	uint32_t first_child;
	// Where the file's name starts among the tree's names.
	uint32_t uri;
	uint16_t child_count;
	uint8_t content;
	uint8_t state;
	uint8_t depth;
	// For the caller: what holds the tile's mesh while state is EARTH_HELD, and the frame from which a failed one
	// is asked for again.
	uint32_t held;
	uint32_t retry_frame;
	// Of a tile set that is held: the last frame whose view went under it. earth_select keeps it.
	uint32_t seen_frame;
} EarthNode;

// A tile set as a tree took it: the tile whose file it is, EARTH_NONE for the first, and where its tiles and
// their names start. They end where the next set's start, as sets are taken one after another.
typedef struct {
	uint32_t parent;
	uint32_t first_node;
	uint32_t first_name;
	// While the tree is pruned: whether the set goes.
	uint32_t going;
} EarthGraft;

typedef struct {
	EarthNode *nodes;
	uint32_t count;
	uint32_t nodes_max;
	char *names;
	uint32_t names_bytes;
	uint32_t names_max;
	// The tile sets taken, in the order they were: made when the first is.
	EarthGraft *grafts;
	uint32_t graft_count;
	uint32_t grafts_max;
	// A tile set had more tiles than there was room left for.
	bool full;
} EarthTree;

// A tree with room for so many tiles and so many bytes of their files' names. False without memory.
bool earth_tree_create(EarthTree *tree, uint32_t nodes_max, uint32_t names_max);
void earth_tree_free(EarthTree *tree);
// Forgets every tile.
void earth_tree_clear(EarthTree *tree);
// Reads a tile set's text into a tree, in place of what it held: the set's root is tile 0. False if the text is no
// tile set.
bool earth_tree_read(EarthTree *tree, const char *json, size_t size_bytes);
// Gives back the room a tree has and doesn't use: it then holds what it holds and no more.
void earth_tree_trim(EarthTree *tree);
// Adds a tile set's tiles to a tree: as its root, for `parent` EARTH_NONE and an empty tree, or as what is under
// the tile whose file the set is, which is then EARTH_HELD. False, with nothing changed, without room.
bool earth_tree_graft(EarthTree *tree, uint32_t parent, const EarthTree *set);
// Forgets the tile sets no view has gone under for more than `idle` frames before `frame`, each with every set
// under it, and closes the tree up over them: the tile whose file such a set is waits for it again. `remap`,
// with room for as many tiles as the tree held, gets where each is now, EARTH_NONE for one forgotten. The first
// tile set always stays. How many tiles went.
uint32_t earth_tree_prune(EarthTree *tree, uint32_t frame, uint32_t idle, uint32_t *remap);
// Says a view still has a use for a tile, though it has not gone under it: every tile set over it counts as
// gone under in `frame`, and so stays.
void earth_tree_keep(EarthTree *tree, uint32_t node, uint32_t frame);
// The name of a tile's file as its tile set gives it, a path on the server; "" if it has none.
const char *earth_uri(const EarthTree *tree, uint32_t node);
// The finest tile with a mesh held that lies under or over a place, given as the unit vector to it from the
// Earth's centre; EARTH_NONE if no mesh held does.
uint32_t earth_find(const EarthTree *tree, const double direction[3]);

// The tiles a little map of the ground about a place is drawn of, from straight above (minimap.h): the mark
// of a tile fine enough for the map, and how many times the map takes tiles twice as coarse as it asked for
// when the finer are more than it has room for.
enum { EARTH_MAP_FINE = 255, EARTH_MAP_TRIES = 4 };
// Which tiles with a mesh held those are, for the ground within `reach` of a place, given from the Earth's
// centre in Earth radii: the coarsest that are wrong by `error_most` or less, and, where none so fine is held,
// the finest there is. Each has a mark, and they come the greatest mark first, to be drawn in that order
// with each kept off the pixels a greater mark has drawn: EARTH_MAP_FINE for one fine enough, which no
// other chosen lies over, and less, by its depth, for one that stands in under finer ones that don't cover
// its ground. How many, `room` at the most.
uint32_t earth_map_tiles(const EarthTree *tree, const double place[3], float reach, float error_most,
	uint32_t *nodes, uint8_t *marks, uint32_t room);

// A view of the Earth: where the eye is, its axes, the tangents of half its field of view, how many pixels a
// length at distance 1 covers, and how many pixels a tile may be wrong by before the tiles under it are wanted.
typedef struct {
	double eye[3];
	float forward[3];
	float right[3];
	float up[3];
	float tan_half_x;
	float tan_half_y;
	float pixels;
	float most_error;
	// The distance from the eye, Earth radii, past which a tile may be wrong by more: twice as much by twice as
	// far, and no more than that. A view along the ground reaches a thousand times as far as it is high, and
	// its far end is under the air's haze. 0 for the same everywhere.
	float relax_from;
} EarthView;

typedef struct {
	// The tiles to draw, in the order to draw them. Where the view wants finer tiles than are held, those that
	// are held are drawn and the finest tile held over the rest stands in for it, after them in the list, so
	// what is sharp stays sharp while the rest arrives. A tile standing in lies over the finer ones too, and
	// is kept from showing through them by the frame's stencil: each tile writes its mark where it is seen,
	// and one standing in is drawn only where the stencil is no more than its own mark (xsdk's compare
	// "greater or equal", of the mark to the stencil). A mark is 0 for a tile with none standing in over
	// it; else 16 times its kind of ground, the nearest ground's the greatest, and how many stand in over
	// it, itself counted if it stands in and one more than its stand-in's if it does not.
	uint32_t drawn[EARTH_DRAWN_MAX];
	uint8_t marks[EARTH_DRAWN_MAX];
	uint8_t standing[EARTH_DRAWN_MAX];
	uint32_t drawn_count;
	uint32_t standing_count;
	// The tiles with meshes held that the view went through to finer ones: not drawn, and the first to stand
	// in when the view turns to where the finer ones aren't held.
	uint32_t passed[EARTH_PASSED_MAX];
	uint32_t passed_count;
	// The tiles whose files the view wants and hasn't, the most wanted first: what shows the worst as it is.
	uint32_t wants[EARTH_WANTS_MAX];
	float want_weights[EARTH_WANTS_MAX];
	uint32_t want_count;
	// How many tiles the view wants a file of in all, and the finest tile drawn.
	uint32_t wanted;
	uint32_t finest;
	// Whether the tiles to draw leave no gap in what the view sees of the Earth, and whether there were more of
	// them than the list holds.
	bool whole;
	bool too_many;
} EarthChosen;

// Chooses a frame's tiles: the tiles fine enough for the view where they are held, finer ones held from before
// where a coarser is wanted and isn't, and the finest held over the rest standing in. What isn't held is asked
// for, first what shows the worst as it is. Of the tiles between one held and the one wanted, every other
// level is passed over: each is a file to fetch and shows only until the next.
void earth_select(EarthTree *tree, const EarthView *view, uint32_t frame, EarthChosen *chosen);
// How many pixels a tile so far from the view's eye may be wrong by.
float earth_allowed(const EarthView *view, float distance);
// How many times finer a tile is than any view from the eye's place could want, whichever way it looked: over
// 1, the tile over it would do from there, and its mesh is only of use again nearer by. A tile the Earth
// hides from there is as fine as can be.
float earth_surplus(const EarthNode *node, const EarthView *view);

// A part of a mesh as its file holds it, little-endian: three floats a vertex, two floats of where in the picture,
// indices of 1, 2 or 4 bytes each, and the picture's own file, a JPEG.
typedef struct {
	const uint8_t *positions;
	const uint8_t *coords;
	const uint8_t *indices;
	uint32_t vertex_count;
	uint32_t index_count;
	uint32_t index_bytes;
	const uint8_t *picture;
	uint32_t picture_bytes;
} EarthPart;

typedef struct {
	EarthPart parts[EARTH_PARTS_MAX];
	uint32_t part_count;
	// Where the mesh's own axes and middle are in Google's Earth: a column an axis, metres.
	double turn[3][3];
	double origin[3];
	char copyright[EARTH_COPYRIGHT_MAX];
} EarthMesh;

// What a mesh's vertices span: how many there are, the sum of their distances from the Earth's centre and the
// greatest of them, Earth radii, and the furthest any is from the mesh's middle.
typedef struct {
	uint32_t count;
	double radius_sum;
	float highest;
	float reach;
} EarthSpan;

// Reads a tile's file, a binary glTF. The mesh points into `glb`. False, with the reason in `why`, if the file is
// cut short or is anything but what Google's tiles are.
bool earth_mesh_read(const uint8_t *glb, size_t size_bytes, EarthMesh *mesh, char why[EARTH_WHY_MAX]);
// Google's metres from the Earth's centre as the app's place, Earth radii.
void earth_place(const double metres[3], double place[3]);
// Where the mesh's middle is, in the app's axes and Earth radii.
void earth_mesh_origin(const EarthMesh *mesh, double origin[3]);
// A part's vertices as the GPU takes them, EARTH_VERTEX_FLOATS floats each, measured from the mesh's middle, and
// what they span added to `span`.
void earth_mesh_vertices(const EarthMesh *mesh, uint32_t part, float *vertices, EarthSpan *span);
uint32_t earth_mesh_index(const EarthPart *part, uint32_t i);

// A mesh's heights as a grid over the ground it covers, for whoever stands or drives on it: the mesh itself is
// on the GPU, and too many triangles to ask one by one. A cell has the height of the highest of the mesh over
// its middle, so a roof and a tree's crown are ground as high as they stand, and a wall is a step.
enum {
	EARTH_GRID_CELLS = 48,
	// A cell no triangle of the mesh is over.
	EARTH_GRID_NONE = 0,
};

typedef struct {
	// East and north along the ground at the mesh's middle, unit vectors, and how far that middle is from the
	// Earth's centre, Earth radii.
	double east[3];
	double north[3];
	double radius;
	// The grid's first corner, east and north of the mesh's middle, Earth radii, and how many cells an Earth
	// radius is each way.
	float first[2];
	float cells_per[2];
	// The lowest cell's height above the sphere and how much higher the highest is, Earth radii; a cell's
	// height is a share of that, 1 to 65,535.
	float low;
	float span;
	uint16_t heights[EARTH_GRID_CELLS * EARTH_GRID_CELLS];
} EarthGrid;

// A part of a mesh as the GPU takes it: vertices of EARTH_VERTEX_FLOATS floats, from the mesh's middle, and its
// triangles' indices.
typedef struct {
	const float *vertices;
	uint32_t vertex_count;
	const uint16_t *indices;
	uint32_t index_count;
} EarthGridPart;

// Makes the grid of a mesh whose middle is at `origin`, in the app's axes and Earth radii.
void earth_grid_make(EarthGrid *grid, const double origin[3], const EarthGridPart *parts, uint32_t part_count);
// How high the mesh stands at a place, a unit vector from the Earth's centre, in Earth radii above the sphere,
// between the cells about the place. False where the grid has nothing.
bool earth_grid_height(const EarthGrid *grid, const double direction[3], float *height);

// Trees. Google's meshes have their trees in them as lumps with a photograph of leaves on them. The app
// leaves them where and as they are, and only draws them more as trees: what of a mesh stands over the
// ground about it and is green sways a little in earth.vert and has a leaf's dapple in earth.frag. No tree
// is taken out of the tiles, kept or put in their place: Google's terms allow no object of one's own made
// from the tiles. How much a vertex is of a crown is a level, 0 to EARTH_LEAF_LEVELS, kept in the whole
// twos of its first picture coordinate, which earth.vert takes off again.
enum { EARTH_LEAF_LEVELS = 7 };
// A part of a mesh as the GPU takes it, whose vertices earth_foliage changes, and how leafy the part's
// picture is at each vertex, 0 to 255 (earth_leafy), or NULL.
typedef struct {
	float *vertices;
	uint32_t vertex_count;
	const uint8_t *leafy;
	// The picture's colour at each vertex, 0xAARRGGBB, or NULL: what earth_lumps takes the ground's grey from.
	const uint32_t *shade;
} EarthFoliagePart;
// How leafy a picture's colour, 0xAARRGGBB, is, 0 to 255: far greener than it is red or blue, and not bluer
// than it is red, as a copper roof is.
uint8_t earth_leafy(uint32_t argb);
// Gives each vertex of a mesh its level: over 0 for one that stands 1.5 m or more over the ground about it,
// the mesh's grid with whatever is narrower than 24 m taken off, is green itself and among green, and
// isn't at the mesh's edge, where the next mesh's vertices wouldn't sway with it. The ground is taken a cell
// wider than it is, so a roof's edge is on its roof and what is a cell from a wall stays still. Every first picture
// coordinate is kept to 0..1 first. With no grid, or one whose cells are over 2.6 m, as a coarse mesh's
// are, every level is 0. How many vertices have a level over 0.
uint32_t earth_foliage(const EarthGrid *grid, const double origin[3], const EarthFoliagePart *parts,
	uint32_t part_count);

enum {
	// A crown's vertex, for the leaves drawn about it: a mesh's vertex, then the way out of the crown there.
	EARTH_CROWN_FLOATS = EARTH_VERTEX_FLOATS + 3,
	// The most triangles of crowns a part's leaves are drawn of: xsdk draws 65,535 indices a call.
	EARTH_CROWN_TRIANGLES_MAX = 21000,
};
// A part's crowns by themselves, from malloc: the triangles whose corners all have a level
// (earth_foliage), and those corners again, each with the unit vector leaves stand out of the crown
// along there: out of its side, and a little up. This is what the leaves are drawn of (leaf.vert), a
// few times over, each further out; it is the mesh's own shape again and nothing is told apart in it
// or kept of it.
typedef struct {
	float *vertices;
	uint16_t *indices;
	uint32_t vertex_count;
	uint32_t index_count;
} EarthCrown;
// Makes a part's crowns, after earth_foliage; `up` is the unit vector from the Earth's centre to the mesh.
// False, with nothing made, for a part that has none or with no memory. A part whose triangles are
// wound the other way round has the same ways out.
bool earth_crown_make(const float *vertices, uint32_t vertex_count, const uint16_t *indices, uint32_t index_count,
	const double up[3], EarthCrown *crown);
void earth_crown_free(EarthCrown *crown);

// Lumps. A photographed mesh has whatever stood on the road that day in it: a parked car is a lump a
// metre and a half high with a car's picture on it. The app draws such a lump pressed flat and
// painted as the road is, where OpenStreetMap has a road (minimap.h, the roadway; earth.vert and
// earth.frag): it is still Google's mesh, every vertex of it, drawn another way, and nothing is told
// apart in the tiles to be kept, listed or used for anything but that frame's picture. How far a
// vertex stands over the ground about it is a level, 0 to EARTH_LUMP_LEVELS, each EARTH_LUMP_STEP_M,
// kept in the whole twos of its second picture coordinate, which earth.vert takes off again.
enum { EARTH_LUMP_LEVELS = 31 };
#define EARTH_LUMP_STEP_M 0.09
typedef struct {
	// How many vertices have a level.
	uint32_t vertices;
	// The colour of the mesh's plain grey ground as its picture has it, each 0 to 1, from the vertices that
	// are on the ground and grey; a road's grey where there were none.
	float grey[3];
	bool has_grey;
} EarthLumps;
// Gives each vertex its level: over 0 for one that stands 12 cm to 2.9 m over the ground about it, the
// mesh's grid with whatever is narrower than 6 m or so taken off, in or beside a cell that stands 30 cm
// or more over it, with nothing as tall as a wall or a tree in the cell or the cells next to it, isn't
// green, isn't a crown (earth_foliage, which is called first) and isn't at the mesh's edge, where
// the next mesh's vertices wouldn't go down with it. Every second picture coordinate is kept to 0..1
// first. With no grid, or one whose cells are over 2.6 m, every level is 0.
void earth_lumps(const EarthGrid *grid, const double origin[3], const EarthFoliagePart *parts,
	uint32_t part_count, EarthLumps *lumps);

// Pieces adrift. A photographed mesh has, beside the ground and what stands on it, small pieces that hang
// in the air and touch nothing: what was left of a wire, a lamp's arm or a sign when the photographs were
// made into a mesh, and from a car they are grey shards over the street. Such a piece isn't drawn. It is a
// matter of which of the mesh's triangles share corners, not of what anything is: nothing is told apart to
// be listed, kept or used, and what is drawn is Google's mesh as it came, less its loose ends.
typedef struct {
	// The part as the GPU takes it: vertices of EARTH_VERTEX_FLOATS floats, from the mesh's middle.
	const float *vertices;
	uint32_t vertex_count;
	// Its triangles, and how many indices: fewer once earth_adrift is done, those kept in the order they had.
	uint16_t *indices;
	uint32_t index_count;
	// How leafy the part's picture is at each vertex, 0 to 255 (earth_leafy), or NULL.
	const uint8_t *leafy;
} EarthAdriftPart;
typedef struct {
	// The mesh's pieces, each the triangles that share corners one with another, and those of them that
	// are small.
	uint32_t pieces;
	uint32_t small;
	// Of the small: those kept as they are at the edge of what the mesh covers, as they are green, and as
	// they touch something that is kept; and those left out, with how many triangles they were.
	uint32_t at_edge;
	uint32_t green;
	uint32_t touching;
	uint32_t adrift;
	uint32_t triangles;
	// More of the mesh would have gone than a mesh has loose ends, so none of it did.
	bool spared;
} EarthAdrift;
// Takes the pieces that are adrift out of a mesh's triangles. A piece is all the triangles that share
// corners, a vertex the mesh has twice counted as one, as it has one again wherever its picture has a seam.
// One is adrift that is no more than 14 m long, wide or high and isn't the mesh's greatest; comes nowhere
// within 30 cm of a piece that is kept, the ground, a wall, or another that itself touches one; is over
// nothing but the mesh, 2 m in from the edge of what it covers, as the next mesh may have what it hangs
// from; and isn't green, as a tree's crown with no trunk under it is still a tree. A part that would have
// no triangle left keeps them all, and a mesh that would lose more than a tenth of its triangles keeps
// them all too, as it then isn't ground in one piece with a few loose ends. False if nothing was looked
// at, for want of memory or of a mesh.
bool earth_adrift(const double origin[3], EarthAdriftPart *parts, uint32_t part_count, EarthAdrift *found);

// The latitude a map means, from the one the app's sphere has a place at: the stretch along the poles' axis moves
// each place by up to a tenth of a degree.
double earth_latitude(double sphere_latitude);
// And back: the latitude the app's sphere has a map's place at.
double earth_sphere_latitude(double latitude);

// The address of a tile's file: the server, the file's name, and the session and key the server wants with every
// request, where the name hasn't them. False if it doesn't fit.
bool earth_address(char *url, size_t room, const char *server, const char *uri, const char *session, const char *key);

#endif
