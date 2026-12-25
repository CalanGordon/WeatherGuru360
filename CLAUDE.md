# An Xbox 360 homebrew app, built with xSDK

This repository is, or was made from, `x360-app-template`: an app for a modified Xbox 360, written in C against
[xSDK](https://github.com/xenosworks/xsdk), an open-source SDK that builds `.xex` titles for the retail kernel. Nothing
here uses Microsoft's XDK or leaked SDK material, and nothing may: facts about the kernel, the GPU or the `.xex` come
from xsdk's docs, Xenia or libxenon.

## The split (the most important rule)

**The Mac only edits, pushes, watches and deploys. Everything Xbox-related is built on GitHub.**

- **On the Mac:** only what macOS ships: git, curl, zsh/sh, osascript, the `security` CLI and the Keychain, plutil,
  openssl, awk, sed. The Mac's work is editing code, committing and pushing, watching the GitHub build, downloading
  the built `.xex`, copying it to the console over FTP, and notifying the user. **Never install a toolchain, a
  compiler, a Homebrew package, Docker or a VM on the Mac, and never try to compile the app there.** If something
  seems to need an install, stop and ask the user first.
- **On GitHub:** the xSDK toolchain, `libxsdk.a`, compiling and packing the `.xex` run only in GitHub Actions on
  `ubuntu-latest` (x86-64, free for public repositories). Never use larger or paid runners.
- **Mac scripts** (`mac/`) are POSIX `sh` and must work with macOS's BSD tools and stock shells: `sed -i ''`, BSD
  `date`, no GNU-only flags, no bash-only syntax, no Python, no `gh`, no `jq` (JSON is read with `plutil -extract`).
- **Secrets:** never commit an IP address, a password or a token. The console's address lives in `mac/.env`, which git
  ignores; the FTP password in the macOS Keychain (`mac/setup-keychain.sh`); the GitHub token in the Keychain through
  git's credential helper, read with `git credential fill`. Never print or log the token or the password, never pass
  either as a command-line argument, and never ask the user to paste one into the chat.
  The user's Cesium ion access token is in the Keychain too (`mac/setup-ion-token.sh`), goes to the console only
  by `mac/push-ion-token.sh`, as a file beside the `.xex`, and is no more to be printed, logged or committed
  than the others. The same holds for the user's Mapillary token (`mac/setup-mapillary-token.sh`,
  `mac/push-mapillary-token.sh`, `mapillary.token` beside the `.xex`).

## How the build works

1. `.xsdk-version` pins xsdk to one commit: `9e6de98f6b5d737bce0fecd2864edae94bdd2637` (2026-11-16) as this is written;
   the file decides.
2. `.github/workflows/toolchain.yml` (run by hand) builds xsdk's GCC 15.3, binutils and newlib for `powerpc-xsdk-elf`
   and `libxsdk.a` at that commit, about an hour, and publishes them as the release `toolchain-<xsdk short sha>`. It
   follows xsdk's `docs/GETTING_STARTED.md`, sections 1, 2, 3, 5 and 8.
3. `.github/workflows/build.yml` (every push, or by hand) downloads that release from `CalanGordon/x360-app-template`,
   so copies of the template reuse it and never build a toolchain; unpacks it at `/opt/xsdk`; builds the app with CMake
   (`CMakeLists.txt`, `-DCMAKE_TOOLCHAIN_FILE=/opt/xsdk/xsdk/cmake/xsdk.cmake`, `xsdk_add_xex(app)`); and publishes
   `default.xex` on the rolling release `latest`, with `build.txt` (the commit and the SHA-256) and `NOTICES.txt`.
4. A build that finds no toolchain release fails saying so. The fix is to run the Toolchain workflow in the template
   repository once (`mac/toolchain.sh` there, or its Actions tab), not to build a toolchain anywhere else.

**Moving to another xsdk commit:** change `.xsdk-version` in the template repository, run its Toolchain workflow, then
push. A copy that needs a commit the template has no release for can run its own Toolchain workflow: `build.yml` looks
for the release in its own repository first.

**Not in the toolchain release:** glslang, and any HTTPS library. This app builds both in its own `build.yml`
("What this app adds to the build", below); a change to the toolchain release itself is still the template's, and
to be agreed with the user first.

## This app: WeatherGuru 360

A live globe: the Earth as it is now, with the sun, the night's city lights, the stars and the air where they really
are, the clouds as the weather satellites see them this hour, a layer of the air with depth to it, and for the
hours before and after as NOAA's forecast model has them, and the ground
in satellite tiles that sharpen as the camera comes down, to 10 m a pixel, standing up at the land's real
heights, mountains and valleys, with the buildings of the place and the trees of its woods and parks
standing on it from a few kilometres up, and over it the forecast from 12 hours back to 48 on, with a timeline
of those hours at the bottom of the screen: temperature, humidity
or rain, and the borders between countries with the names of countries, towns, airports and mountains. The
graphics are the point of it. And a car to drive over it, anywhere, and to hear: its engine through the gears,
its tyres, the road and the wind.

**With a Mapillary token on the console** (`mapillary.token` beside the `.xex`, which
`mac/push-mapillary-token.sh` copies there from the Keychain) the car drives through the street, on rails,
where anybody has photographed it: Mapillary's street-level photographs, each laid on the mesh Mapillary
made of what it saw, in place of the ground while the car is among them.

**With a Cesium ion access token on the console** (`ion.token` beside the `.xex`, which `mac/push-ion-token.sh`
copies there from the Keychain) the ground, the buildings and the trees are instead Google's Photorealistic 3D
Tiles, Google Earth's photographed cities and land, streamed through the user's own free Cesium ion account.
The app then fetches none of EOX's tiles nor OpenStreetMap's buildings, and gives their memory to Google's
meshes. Without the token it is as described above, and both ways are kept working.

- `src/main.c`: the frame loop, the controls, the text on screen, and the check of the first frames.
- **The text on screen** is `src/main.c`'s: a card at the top left with the app's name, whose it is (Calan
  Gordon Technologies), the place, the moment and the forecast there (`hud_rows` has its lines' places, which
  the forecast's bar and the names' keep-out go by); two lines of what the buttons do at the bottom left
  (`hints_for`), the pad's four as dots of their colours, which xsdk's font has (U+25CF); under those the
  lines of whose things are (`credits_for`, one list, of which Google's and Mapillary's stay when X hides the
  rest); and the timeline and the little map over the buttons' lines, so a line more of credit moves all of
  them up. The panels under the text, the cross at the frame's middle and the ring about a chosen aircraft
  are rounded rectangles the globe draws before the text (`GlobePanel`, 24 at the most;
  `src/shaders/panel.frag` with `bar.vert`). X goes from the text, to the text with the lines of how each
  source stands and the frame rate (`App.details`), to none; D-pad down goes through the layers, all of
  them, the borders and names without the aircraft, none. A line of text is 115 letters across the part of
  a 720p frame every television shows.
- `src/aircraft.c`: the aircraft in the air now, with no xsdk call in it. The OpenSky Network's `states/all`
  is the whole world's in one answer, 1.1 MB of JSON, an array a state, to anybody, 400 credits a day of
  which the world costs 4; adsb.lol's `v2/point/<lat>/<lon>/250`, and adsb.fi's the same under another
  address, is readsb's JSON of those within 250 nautical miles, with each one's type and registration.
  Both are read into one list in order of address (`aircraft_merge`): the later word of an aircraft wins
  and keeps what the other knew, and one unheard for five minutes is forgotten. What is drawn is a fix
  each (`aircraft_fix`): its place on the unit sphere, how far that moves a second, its height, and when it
  was there, in seconds from the list's own start, as a float has no room for seconds since 1970; under
  Google's tiles at that sphere's latitude. `src/aircraft_loader.c` asks on a thread: the world's every
  three minutes, which is five hours of the app a day, and the place looked at, rounded to a hundredth of
  a degree, every eight seconds from under 2,500 km, adsb.fi after two failures of adsb.lol.
  `src/aircraft_draw.c` holds each as a picture of four corners, twice over, a new list written 400 a
  frame into the one no queued frame reads. `src/shaders/plane.vert` moves each on along its way by the
  moment drawn, so nothing is written between two answers; turns its nose the way it goes as the screen
  shows that; keeps it `aircraft_least_px` pixels by half at the least, 4 from far out and 9 from near, and
  as large as it is from close by; and puts it away when the Earth is between. `plane.frag` works an
  airliner's shape out, with a dark edge. No depth is tested, so one shows through a mountain or a house.
  `src/globe.c` draws them after the borders. `src/main.c` (`aircraft_frame`) lays the run's seconds over
  the clock's, which counts whole ones, finds the ten nearest the frame's middle (`aircraft_spots`), names
  them from under 3,000 km, and gives the one within 26 pixels of the cross a ring and a line of what is
  known of it. They show only while the clock stands at now. All three sources give their data for use
  that earns nothing, and OpenSky's isn't to be passed on, so the previews draw a made-up sky
  (`preview_air_<n>.jpg`) and the host test reads answers made up in the servers' shapes.
- `src/hangar.c`: the aircraft near the camera as models, with no xsdk call in it. adsb.lol's and adsb.fi's
  answers give each aircraft's type as ICAO has it (`t`, "A20N", "B738"), the kind of thing it says it is
  (`category`, "A3" a large aircraft, "A7" a rotorcraft), how far it leans (`roll`) and how fast it climbs
  (`baro_rate`, `geom_rate`); OpenSky's world has none of those, so a type is known only within 250
  nautical miles of the place looked at. `aircraft_kind` in `src/aircraft.c` makes of them one of nine
  kinds: by the type, 550 of them in a table and the rest by their first letters; else by the category;
  else by height and speed, which is a guess. `hangar_model_for` gives a kind one of thirteen models, and
  a type its own length where the table has it (`LENGTHS`, 190 types), so an A321 is an A320 drawn 44.5 m
  long: an Airbus A320, a Boeing 737, 787 and 747, an Airbus A350 and A380, an ATR 72, a King Air, a
  Cessna Caravan, a Gulfstream G650 (which regional jets are drawn as too), a light aircraft, a helicopter
  and an F-16. `tools/hangar.c` makes `hangar.bin` of others' models on GitHub's machine (`src/hangar.h`
  has the format, "WGH1", and whose each is): each a binary glTF, turned to the car's axes, x left, y up, z
  the nose, at its kind's length, a vertex the fleet's five words, its picture 512 pixels a side at the
  most as DXT1, or for a model of plain colours a picture with a square of each; the tool fails the build
  if what comes out isn't an aircraft, its fin behind its middle and over its middle line.
  `hangar_choose` takes the 24 nearest the camera of those within 300 km, in the view and not behind the
  Earth; the rest stay the small pictures, which `plane.vert` puts away for those nearer than the furthest
  model (`within`). `hangar_stand` stands one where it has flown on to, its nose the way it goes and up as
  it climbs, leaning as it said, as long as its type is, and from far off longer: 40 pixels at the least
  from within 60 km and 22 at 300 km (`hangar_least_px`), as an airliner 10 km off is four pixels.
  `src/hangar_draw.c` holds the models in GPU memory, taken before Google's pool, and draws them with the
  traffic's `fleet.vert` and `fleet.frag`, the furthest first, **each in a slice of the frame's depth of
  its own** (`hangar_slice`): a sheet behind it, drawn with no colour and no test, sets the depth there to
  the slice's far end, then the model is drawn against that, so it hides what of itself is behind and
  shows through the ground and the clouds, as the pictures do. By night a model is lit as by a bright
  moon at the least (`hangar_pixel_constants`), as otherwise it is black on black. `src/globe.c` draws
  them after the pictures. **What it can't do:** the world's aircraft further off than 250 nautical miles
  have no type and are a guess by height and speed; a model is its kind's, so a 777 is a 787 and an
  Embraer an A320; propellers and rotors don't turn; nothing has its airline's colours; the amvlab
  airliners have pictures, the smaller models plain colours.
- `src/globe.c` and `src/shaders/`: the maps and the tiles as textures, the ground, the stars and the air;
  `src/camera.c` the view, `src/sun.c` the sun's place, `src/mesh.c` the stars. Axes and matrix conventions are in
  `src/vecmath.h`.
- `src/clouds.c`: the clouds, with no xsdk call in it: the satellites' map with the ground taken out of it,
  as it is infrared and shows cold ground as it shows cloud; that map wrapped onto a cube, which a shader
  looks up by direction; the noise that gives them billows; the heights the layer is drawn between for a camera;
  and the part of the frame it shows in. `src/shaders/cloud.frag` follows each pixel's ray through the layer a
  step at a time, into a frame of the clouds' own, a quarter of the screen's pixels or fewer if the console
  takes too long over them, which sits in eDRAM past the display's and is resolved to a texture;
  `src/shaders/over.frag` lays that over the ground, and `src/shaders/globe.frag` keeps their shadows.
  From under the clouds a ray that meets the ground comes to none, so their frame is drawn only in the rows
  with a ray that clears the ground (`clouds_bounds`), and from a car looking down not at all.
  **The clouds keep off the ground.** The layer is from 1.9 km to 12.7 km (`TRUE_BASE`), over the land
  under a camera that is within 6 km of it and over the sea for one from 16 km up (`clouds_layer_for`), as
  cloud stands over a plateau as it does over the sea: measured from the sea, a city on high land was inside
  it. A camera inside the layer has room about it with no cloud (`CloudsLayer.clear`), 1.4 times its height
  over the base, more the flatter it looks down through it, and none of it from 40 km up, so the ground
  and the city show from every height. The clouds' shadows are a little over half as dark from under 3 km
  as from 32 km and over (`clouds_shadow`): at their darkest a street under cloud had less than half the
  day's light. None of this is a real height of cloud: the satellites' picture has none, and the model's
  layers are only low, middle and high.
- `src/tiles.c`: the ground as a quadtree of tiles, with no xsdk call in it: which tiles a view needs, the patch of
  sphere each is drawn as, which are held as textures, and what a patch shows until its own arrives.
  `src/tile_loader.c` fetches them on four threads, from `cache/s2/` beside the `.xex` or from EOX.
  `src/files.c` reads and keeps the files of both caches, and asks whether one is there before it opens it,
  as xsdk logs every open that fails.
- `src/terrain.c`: the land's heights, with no xsdk call in it: Mapzen's Terrain Tiles as Amazon keeps them,
  PNGs whose colours are metres; the height at a place; and a patch's relief, for each vertex of the ground's
  grid its height and its slope. `src/shaders/tile.vert` takes the relief in a second stream, lifts the vertex
  off the sphere by it and has `globe.frag` light the slope by the sun. Patches of a level give the vertices
  they share the same numbers, so the ground has no cracks. `src/terrain_loader.c` fetches the tiles on two
  threads, from `cache/dem/` beside the `.xex` or from Amazon, with the whole Earth's built in
  (`assets/land_0.png`). `src/globe.c` holds the reliefs in one block of GPU memory and makes a few a frame,
  a patch drawn level at its land's height until its own is made; `src/tiles.c` draws a tile only if its land,
  as high as it stands, reaches the view; and `src/camera.c` stands the camera on the land it looks at, over
  the land under it.
- `src/city.c`: the buildings, with no xsdk call in it: a place's vector tile from OpenFreeMap (a protobuf of
  OpenStreetMap's outlines and heights) made into a mesh of walls and roofs, each roof with its courtyards cut
  out of it, the tiles near a place, and the
  address the server keeps them under. `src/city_loader.c` fetches the tiles and makes the meshes on two
  threads, from `cache/osm/` beside the `.xex` or from OpenFreeMap, gzipped. `src/city_draw.c` holds the
  meshes in blocks of GPU memory, a part of a mesh each, written a part a frame, and draws them with
  `src/shaders/city.vert` and `city.frag`: each from its
  tile's middle, as the ground is drawn from the camera, with windows that mirror the sky by day and are lit
  by night. A part holds buildings that stand together, and only the parts the view has any of are drawn.
  Each building stands on the land: `src/city_loader.c` waits for the heights under a tile, the ground's own
  at the corners of its finest cells, and `src/city.c` puts a roof at its height over the land between its
  outline's corners and each wall's foot a little under the land at its own corner.
  Trees are in the mesh too, after the buildings and in parts of their own: `src/city.c` plants them where the
  tile's `landcover` layer has a wood, a park, an orchard or scrub, one to a cell of 14 m or so, none where a
  building is, the same each time for a tile; a tree is a crown of ten triangles, which `city.vert` knows by
  its way along a wall being under 0 and `city.frag` paints green. A mesh has 7,280 at the most, left out by
  chance past that, and they stand only within 1.3 km of the place looked at: a part of trees all further
  off isn't drawn.
- `src/earth.c`: Google's Photorealistic 3D Tiles, with no xsdk call in it: the tree of tiles as its tile sets
  (JSON, read by `src/json.c`) arrive and are grafted on, and are forgotten again once no view has gone under
  them for a while and the tree nears full; each tile a box, how far wrong it is and a file's
  name; which tiles a view draws and which files it wants (`earth_select`: every tile held that the view
  wants is drawn, and where finer ones are still to come the finest held over them stands in, drawn after
  them and kept from showing through them by the stencil, `EarthChosen.marks`; what shows worst as it is
  is asked for first, every other level on the way down is passed over, and ground past sixteen times the
  camera's height over its own may be up to twice as wrong, so a view tipped to the horizon asks for
  hundreds of tiles and not thousands); how little a view from the eye's place, looking any way, could
  use a tile (`earth_surplus`); a tile's file, a binary glTF of positions,
  picture coordinates, indices and a JPEG; and Google's metres from the Earth's centre as the app's place,
  stretched along the poles' axis so the flattened Earth lies on the app's sphere. So a place has another
  latitude on that sphere than on a map, by up to a tenth of a degree: `earth_latitude` and
  `earth_sphere_latitude` turn one into the other, and `src/main.c` keeps the camera over its place as the view
  changes. `src/earth_loader.c` opens a session (the token to Cesium, which answers with Google's address and a
  key for some hours; the first tile set, whose names carry the session) and fetches on six threads, each
  mesh's pictures packed as DXT1 (`src/image.c`), and opens another when Google starts refusing the old.
  `src/earth_draw.c` holds the meshes and their pictures in blocks of GPU memory handed out 4 KB at a time,
  makes room for what arrives first of what no view from the eye's place could use (finer by twice or more
  than any would ask for, or behind the Earth), then of what has been neither drawn nor gone through for
  300 frames, the longest first, so looking down again finds what was there and a coarse tile under the
  fine ones is kept to stand in for them; keeps the tile sets over anything still of use from being
  forgotten; asks for less detail when the view wants more than
  fits; and draws them with `src/shaders/earth.vert` and `earth.frag`: each from its mesh's middle, as the
  ground is drawn from the camera, the photograph as it is by day, under the clouds' shadows, and dimmed to
  moonlight by night. **The picture is read twice,** the second time a level blurrier (a sampler whose
  least level is 1 and whose bias is 1): what the two differ by is an edge where it is much and the grit
  of the picture's packing where it is little, so from under 300 m an edge is made more of and what is
  plain is taken half the way to the blurrier one; what is bright has a little glow from the blurrier
  one; and the colours are graded, a little more of them, the darks darker, warmer by day. What is green
  has, from under 60 m, a grain from the noise the clouds have, which is no detail of the place, only a
  texture for the eye to rest on, and a road or a wall an eighth of it, where the whole of it was a mottle
  that looked like noise. A picture whose sides are powers of two, the lesser 256 or more, is kept with two
  halvings of itself (`image_to_dxt1_levels`), and the pictures are looked up between levels and four
  times over along a slant (`PICTURE_ANISOTROPY`), so a street seen along itself neither glitters nor
  smears. Two samples a pixel don't fit the frame's 10 MB of eDRAM at 720p, so there are none.
  **Trees** are Google's own, lumps of the mesh with a photograph of leaves on them, and are left where
  and as they are, only drawn more as trees: as a mesh arrives, `earth_foliage` gives each vertex a level,
  0 to 7, of how much it is of a crown: it stands 1.5 m or more over the ground about it, the mesh's grid
  with whatever is narrower than 24 m taken off; the picture is green there (`earth_leafy`), at the vertex
  and about it, and no bluer than a leaf is, as a copper roof is; and it isn't at the mesh's edge, where
  the next mesh's vertices wouldn't go with it. Only a mesh whose grid has cells of 2.6 m or less has any.
  The level rides in the whole twos of the vertex's first picture coordinate, as a vertex is five floats
  and stays so. `earth.vert` sways a crown by 18 cm at the most, in two waves that cross the ground, a
  whole number of each to a repeat of the grain, so that meshes side by side sway as one; `earth.frag`
  has it darker, as the inside of a tree is. **Its leaves are drawn about it:** `earth_crown_make` keeps
  the triangles whose corners all have a level again by themselves, each corner with the way out of the
  crown there, in the mesh's own GPU memory after its indices, and `earth_draw_leaves` draws them three
  times over with `src/shaders/leaf.vert` and `leaf.frag`, 14, 28 and 43 cm out, each layer keeping only
  what is within a leaf of a picture of leaves of the app's own (`leaves_picture` in `src/leaves.c`: 130
  leaves, pointed at both ends, each with a lighter rib and its own lightness, in a square of 256 pixels
  that repeats every 1.1 m, so a leaf is 13 cm long) and where a noise says leaves clump, fewer the
  further out, lighter, and going further with the gust; the picture is laid on from whichever of the
  three sides the crown faces most, at a level of it worked out from the distance in `leaf.vert`, as the
  GPU's own choice would be wrong where the side changes;
  what isn't green in the photograph has none. They are whole within 70 m of the camera and have thinned
  out to nothing by 150 m. A sway of 11 cm and no leaves, which the first build of this had, nobody could
  see from 48 m over a car. Google's terms rule out telling objects in the tiles and making one's own of
  them ("Object detection or identification"; overlays not "derived by hand or machine" from the tiles),
  so no tree is taken out, listed, kept or replaced: this is how the tiles themselves are drawn.
  **What stands on a road goes down onto it,** near a driven car. As a mesh arrives, `earth_lumps` gives
  each vertex another level, 0 to 31, of 9 cm: how far it stands over the ground about it, the mesh's
  grid with whatever is narrower than 3 m or so taken off, if that is 0.3 to 2.9 m, a parked car as the
  aeroplane saw it; none next to anything taller or to a step in the ground, which is a wall, none on
  what is green or a crown, and less toward the mesh's edge. It rides in the whole twos of the second
  picture coordinate. The mesh's vertices that are on the ground and grey give the mesh its road's grey.
  A mesh within 170 m of the car is drawn with `src/shaders/earth_road.vert`, which is `earth.vert` and
  the roads besides: up to six pieces of road from the mesh's own middle (`minimap_roadway` in
  `src/minimap.c`, of the little map's window of OpenStreetMap's roads, each as wide as its kind is
  taken to be, 6, 12, 21 and 24 m, which is generous, as a map of roads has their middles and not their
  widths, and the main street of a city's middle is six lanes), worked out for six meshes a frame. A
  vertex on a road goes down by its level, and `earth.frag` paints what went down the road's grey; on a
  road the plain is smoothed more and an edge made more of.
  Where the roads are is OpenStreetMap's word, not anything read out of the tiles, every vertex is still
  the mesh's own, and nothing is listed or kept: Google's policy page rules out "Object detection or
  identification" as a use that isn't showing the tiles, and says nothing of how they are drawn. **What
  it can't do:** a car that is only flat in the picture stays, as by its colour alone it can't be told
  from a shop's sign or a line on the road; so does one under a tree, against a wall or across two
  meshes; whatever else is low and within a road's width goes down with the cars, a bin or a low wall;
  and it is only near the car, as only there are the roads known. Build 1ca471f's run showed the cars
  parked along a main street as lumps of a metre or so, which is what this is for, and beside the trees
  grey shards as high as they are, most likely lamp posts as Google's meshes have them.
  **What hangs in the air and touches nothing isn't drawn.** Google's meshes have small pieces that no
  triangle joins to anything, what was left of a wire, a lamp's arm or a sign when the photographs were
  made into a mesh: from a car, grey shards over the street. As a mesh of a street or a few arrives,
  before its grid, its trees and its lumps are made of it, `earth_adrift` takes them out of its
  triangles: a piece is all the triangles that share corners, a vertex the mesh has twice (it has one
  again wherever its picture has a seam) counted as one; one goes that is 14 m long, wide and high at
  the most, isn't the mesh's greatest, comes nowhere within 30 cm of a piece that is kept (the ground, a
  wall, or another that itself touches one), is 2 m or more in from the edge of what the mesh covers,
  as the next mesh may have what it hangs from, and isn't green, as a crown with no trunk under it is
  still a tree. A mesh that would lose more than a tenth of its triangles so is left whole. It goes
  by which triangles share corners and not by what anything is, and nothing is
  listed or kept. **What it can't do:** a shard that stands on the ground, or comes within 30 cm of a
  wall or a tree, stays, as does one at a mesh's edge. The log says how many went and how many were
  kept for which reason (`earth: ... pieces that hung in the air ...`): read that before changing the
  numbers.
  A mesh that reaches under 500 m from its middle also has its heights kept as a grid of 48 by 48 cells
  (`EarthGrid` in `src/earth.h`), each the highest of the mesh over the cell, made on the loader's thread and
  kept with the mesh: the mesh itself is on the GPU and too many triangles to ask, and the car and its
  camera stand on those grids.
  `src/globe.c` draws them in place of its own ground once they cover the view and the camera is under
  5,000 km (`GLOBE_EARTH_UNDER`), with the
  clouds and the air over them, and the logos Cesium and Google ask for; `src/main.c` writes whose the
  pictures in view are. From further out the ground stays the globe's own, which is the better picture
  there: its sea mirrors the sun, its night has the cities' lights and its land the relief, none of which
  a photograph has, and the tiles from there show nothing more; `earth.frag` gives Google's sea the same
  glint from under that height, taking for sea what is far bluer than it is red and 30 km or more from
  the camera, as nearer than that a shadow is as blue. **What their terms ask** (Cesium ion's Community
  plan and Google's Map Tiles API
  policies): nothing of Google's is kept on disk, only in memory while it shows; the logos and the names show
  wherever the tiles do; no other map is drawn on or beside them, so a field of the forecast is painted on the
  globe's own maps and the tiles come back when it is put away, and the little map's ground is the tiles
  themselves (`src/minimap.h`); the borders and the names are an overlay of
  the app's own, which Google's policies for these tiles allow ("You may overlay your own 3D objects", none
  of it traced from the tiles), so they lie over the tiles, with no name over the logos or over Google's
  names, Natural Earth credited on a line apart from Google's, and those lines kept when X hides the app's
  own text; and the token is one person's, for their own
  use, with 1,000 sessions a month. The token, Google's key and the session are never logged, nor any address
  that holds one.
- `src/car.c`: the car, with no xsdk call in it: A puts one on the ground where the camera looks, and the pad
  then drives it. The model is Khronos's "Car Concept" (Eric Chadwick, Darmstadt Graphics Group GmbH, CC BY
  4.0), which `tools/car.c` makes into `car.bin` on GitHub's machine, built into the `.xex` (`src/car.h` has its
  format): 208,000 triangles in a body and four wheels, each material a colour with how glossy and how much a
  metal it is, the model's picture of how much light reaches a place a number at each vertex, the engine and
  the Khronos logos left out. The car stands on whatever a callback says the ground is, at its four wheels,
  tips to it, falls where it ends, and is stopped by a step up of half a metre within the last metre before
  its nose, which a wall is and a steep street isn't; one met at a slant it slides along, turning from it
  and slowing, and only one met head on stops it. `src/car_draw.c` holds the model in GPU memory and draws
  it with `src/shaders/car.vert` and `car.frag`, from the car's middle as the ground is drawn from the
  camera: a shadow under it, then what is solid, then the glass, paint and metal mirroring a sky and a ground
  of the hour's colours, lamps lit by night. `src/globe.c` draws it after the ground, which hides what of it
  is behind a house, from within 800 m. `src/main.c` has the controls, the camera behind the car (`chase`),
  which has three views that a click of the right stick goes through: from 48 m over the car, tipped 28
  degrees and looking a little ahead of it, more the faster it goes, which is the one it starts with;
  close behind it; and far behind it. It
  looks under the whole line from the car to itself and a little to either side, comes nearer at once
  and steeper where a wall, a roof or a tree would stand between, and goes back out gently, and the ground
  the car asks for: with Google's tiles the road of the map about it (`src/roadbed.c`); else the land's own
  heights. The car's credit shows while there is a car.
- `src/motor.c`: the car's engine and gearbox as far as its sound needs them, with no xsdk call in it. The
  car goes by its pedal and has no engine, so this says how fast one would turn in a car that goes so
  fast with the pedal so far down: an automatic of five gears that changes up at 2,300 to 6,250 turns a
  minute by how far the pedal is down and down at 1,250 to 3,300, a quarter of a second a change with
  the throttle shut through it, 820 at rest, 2,500 with the pedal down and the car held, 6,600 at the
  most; and how hard it pulls or is held back (`load`), which is what an engine's sound changes with.
  None of it moves the car.
- `src/sound.c`: what is heard, with no xsdk call in it: a mixer that fills 256 samples of six channels at
  48 kHz, as the console's driver takes them. **The engine is recordings** of one at seven steady speeds
  (`sounds.bin`, "WGS1" in `src/sound.h`, which `tools/sounds.c` makes on GitHub's machine: Stunt Rally
  3's, CryHam's, made with an engine simulator): the two about the engine's speed are played together,
  each faster or slower by what the speeds differ by, faded one into the other at equal power, louder and
  brighter the harder it pulls and duller with the throttle shut. The road under the tyres and the wind
  are noise the mixer makes, by the car's speed; a slide is a recording of a tyre (qubodup's), when the
  car is turned at over three quarters of its weight sideways or braked harder than a road gives; a
  scrape along a wall is noise, a thump a recording (CryHam's) with its low part to the low channel, the
  starter a recording (looneybits') when a car is placed; and the four nearest of the traffic's vehicles
  are heard from where each is, higher as they come and lower as they go. The camera's view decides how
  far off it all is (`SoundScene.far`). What is mixed is bent to within -1 to 1 and never cut off. The
  centre channel is left empty. `src/sound_out.c` is the part on the console: xsdk's audio
  (`xsdk_audio_open`, `xsdk_audio_next_frame`, `xsdk_audio_queue_frame`) fed by a thread of its own, and
  closed by the guard before it starts the app again. `src/main.c` (`sound_frame`) says each frame what
  should be heard. On the street's photographs the engine is heard and the rest isn't. **Nobody has heard
  it yet as this is written:** the balance of the engine against the road, the wind and the traffic was
  set by sums, with the engine's clips as loud as one another (`tools/sounds.c`), and the host test logs
  how loud each part comes out (`mac/build-log.sh "sound:"`). On the console read `sound:` in the log
  first: the engine's speed and gear, how many frames the driver took and how many times it had none
  ready, each of which is a gap that is heard, how long a frame took to mix of the 5.3 ms there are, and
  the loudest sample. **What it can't do:** it is one engine, a simulated one, for every car; there is no
  exhaust's crackle, no gearbox whine, no horn, and no sound of anything but the car and the traffic.
- `src/roadbed.c`: the car's ground where the ground is a photographed mesh, with no xsdk call in it. The
  meshes' grids are their skin, the highest of each cell, so a parked car, a tree and a lamp post are in
  them as the road is: the first build stood the car on those, tipped, in the trees or stuck. So a map of 80
  by 80 cells of a metre about the car is made of the finest grids held (`earth_draw_near`,
  `earth_draw_top`), behind the camera too, and whatever stands on it narrower than nine metres is taken
  off (the least within four cells, then the greatest of those, and never over the skin): the road goes on
  under a parked car and a tree's crown, and a house keeps its walls. The map is made a few rows a frame, a
  little ahead of the car, the one before it in use until it is whole; the camera keeps over the skin, the
  car on the road.
- `src/street.c`: the view from the street, with no xsdk call in it: Mapillary's street-level photographs,
  each with where its camera stood and looked and a mesh of what it saw, which Mapillary made of the
  photographs themselves (structure from motion). The server's answer for a place (JSON), a mesh's file (a
  protocol buffer of vertices in the camera's own frame, x right, y down, z ahead, and triangles), the sums
  that put a mesh on the app's sphere from the photograph's rotation (an angle about an axis, east-north-up
  into the camera's frame), and the way along a street: which photograph is next ahead of one, to its left,
  to its right or behind it (`street_next`), which were taken by one rig at one spot (`street_mates`), and
  which a car joins the street at (`street_enter`).
  `src/street_loader.c` keeps, on two threads, a list of every photograph within 300 m of the car, asked for
  a cell of 100 m at a time, those ahead of the car first, without the files' addresses, which is what makes
  an answer long (a cell of a city's middle has 1,800 photographs, and the server gives 2,000 at the most,
  5 ms a photograph); and on
  three more threads makes ready the photographs the app names, the first first: where a photograph's files
  are, asked for eight at once by name, then its mesh and its picture, the picture packed as DXT1. The
  user's Mapillary token goes in a
  header. A panorama, which a 360-degree camera took and which shows all the way round, is fetched 2,048
  pixels wide and not 1,024, as a view is a fifth of its width; it is taken before any photograph that
  looked one way, both where the car joins and for the next along the way (`street_enter`, `street_next`),
  and is drawn alone, with nothing laid about it.
  `src/street_draw.c` holds twenty-four photographs on the GPU, each with a texture of 2,048 by 1,024 that a
  panorama fills and another photograph a quarter or so of, and draws them with `src/shaders/street.vert`
  and `street.frag`: each pixel of a mesh shows the photograph where its camera's lens saw that place, so the
  picture lies on the walls and the ground it is of and they shift as the view moves. **The car is on rails
  along them** (`street_frame`, `rail_plan` and `rail_stand` in `src/main.c`): the view is from where a
  photograph's own camera stood, level as it was, where the frame is the photograph itself, with the car on
  the road 7 to 9 m ahead; the right trigger glides the camera to the next photograph, which fades in over
  the one left through the middle of the way; the left stick held over takes the first street that leaves
  that way, the left trigger at a stand turns back, and the right stick looks round. The way straight on is
  worked out fourteen photographs ahead from the list, and those, the first of each turn off it and what
  fills the view are asked for before the car is there; it goes no faster than can stop at the last one
  held, so it slows for a photograph rather than stops, and a car that goes fast passes photographs over.
  A forward camera's picture is only of what was ahead of it, so about it are drawn the nearest photographs
  that looked other ways (`street_surround`), or a panorama where there is one, and behind those up to
  three taken further back along the street that looked the same way, whose pictures have in them the
  walls beside it (`street_behind`), each on its own mesh and in
  its own hundredth of the frame's depth behind it, and under them all a floor of a road's grey, so there
  is something all round; the car, within 25 m, is in front of them all. Every camera is taken to have
  stood 2.2 m over a level road. The car joins from
  within 18 m of a photograph that looked its way and has another ahead; where the photographs end, or when
  the left stick is clicked, it stands on the ground again and is driven freely as before. The street's
  photographs are a mode, off when the app starts: a click of the left stick in the car turns them and
  their lines on, and another off. On the
  photographs Google's tiles are chosen from 150 m over the car, not by the view, which would ask for a
  town's worth of them and take the network from the photographs. The first build
  drew the photographs about a freely driven car instead, each on its mesh in the world, and from behind a
  car they were smears, tilts and holes: a photograph is only true from near where it was taken.
  `src/globe.c` draws them in place of the ground while the car is on them, with the air's own sky where
  they show none and no cloud; none of Google's tiles are drawn then, nor their logos.
  **What Mapillary's terms ask**: the photographs are their contributors', CC BY-SA, so Mapillary,
  the licence and the nearest photograph's contributor are named on screen wherever they show, X or no X;
  nothing of them is kept on disk; and the token, and a photograph's address, which is signed, are never
  logged.
- `src/roads.c`: the yellow lines on the roads that have street photographs, with no xsdk call in it:
  Mapillary's coverage, a vector tile (a protocol buffer) of the line each run of photographs was taken
  along, a map of the web's tiles of level 13, 3 to 5 km a side. A city's middle is 550 KB of them packed
  and 56,000 pieces of line, most over one another, as a busy street was driven many times: each line is cut
  into pieces of 40 m or so, the lines of panoramas first (the tag `is_pano`), so that a street both kinds
  ran is the panoramas', and a piece left out where one of its direction has been before, by cells of 24
  of a tile's 4,096 units, or coarser until 12,288 fit; the pieces are kept in order of place. A thread of
  `src/street_loader.c` keeps the tile under the place looked at and the two nearest it; a tile's address
  has the token in it, as the server takes it no other way, so it is made where it is used, wiped, and never
  logged. `src/roads_draw.c` holds each piece as a ribbon in 4 MB of GPU memory, at the height the ground
  has at its ends, written 320 a frame round and round, as the ground changes while finer meshes arrive:
  the road of the car's own map where that reaches, else the finest mesh's skin, else the land's heights.
  `src/globe.c` draws them with `src/shaders/road.vert` and `road.frag`, yellow, or blue where the photographs
  are panoramas, which a ribbon's corners say by being numbered 3 and 4, each from its tile's middle: once
  through everything, faint, and once whole where nothing stands in front, their depths 3% nearer than the
  ground's so a line a little under the mesh still shows. A piece that goes behind the camera is cut off
  in front of it, where a border's ribbon would be put away. They show from under 6 km, while the street's
  photographs are on and the car isn't on them, and are an overlay of the app's own on Google's tiles, as
  the borders are, with Mapillary named on a line apart from Google's. `src/main.c` also says, for a car
  that is on no photograph, how far the nearest is and which way (`hint_m`), and the car joins from within
  25 m.
- `src/minimap.c`: the little map at the bottom left while the car is driven, with no xsdk call in it:
  the roads, the street names and the place names of OpenFreeMap's vector tiles, the ones the buildings are
  made of (`transportation`, `transportation_name` and `place`), so of anywhere on Earth; a tile's roads by
  kind, lane, street, main road and motorway, tunnels left out; the window of them within 240 m of the
  car, in metres, the least kinds first so the greater are drawn over them; which named road the car is on;
  the names written on the map, four at the most, the weightiest roads first, each at a piece of its road
  away from the car's mark, none over another, and kept where they are while they fit, so they don't jump;
  and the roads as ribbons. xsdk's font has Latin, Greek and Cyrillic, so a name is taken as `name:latin`
  has it, else `name`, else the road's number, and a name the font can't write is none.
  `src/map_loader.c` keeps the window on a thread: the tiles from `cache/osm/`, which it shares with the
  buildings' loader (`city_loader_tile`), or, over Google's ground, where nobody else fetches them, from
  OpenFreeMap itself; a new window when the car has gone 45 m. `src/minimap_draw.c` holds the ribbons in
  GPU memory, twice over so a frame queued still has its own, and draws them with `src/shaders/map.vert`
  and `map.frag`: a dark edge under each road, then the road, lighter and wider the greater it is, and the
  car's mark, the map turned as the camera is. `src/main.c` puts it over the text at the bottom left and
  writes the names, an N where north is, the road the car is on and the place beside it, and whose the
  roads are, which stays when X hides the app's text. **Over Google's tiles the map's ground is the tiles
  themselves**, from straight over the car (`earth_draw_map` in `src/earth_draw.c`): Google's terms keep
  any map of another's from beside theirs ("with or near a non-Google Map") and allow one's own overlay
  on their tiles, which the roads and names are, credited apart. `earth_map_tiles` in `src/earth.c`
  chooses them: the coarsest held that are wrong by ten of the map's pixels or less, a coarser one
  standing in where they don't reach, kept off their pixels by the stencil, and coarser ones for all of
  it when the fine are more than 16 or 260,000 triangles. Without Google's tiles, and on the street's
  photographs, the map has a plain ground.
- `src/leaves.c`: leaves, with no xsdk call in it: the picture of leaves the trees' crowns are drawn with
  (above), and the leaves that lie on the road about a driven car. 900 at the most, within 28 m of the
  car, each the leaf of a square of 60 cm of the ground that the sums say has one, on a road or within
  0.8 m of it (`minimap_road_away`, of the roads near the car, `minimap_near`, by narrower widths than
  the meshes are told, 6, 10, 14 and 17 m, and nowhere over 1.2 m higher than the road's middle, which
  a roof beside a narrow street is), three in ten of the
  squares along a kerb and a quarter of that down the road's middle; a square has one leaf at the most and
  no other until that one is gone, so what the car blew away stays away. Once the field has filled, new
  leaves lie only 20 m or more from the car. The car raises every leaf under it and some of those beside
  and behind it, from 1.5 m/s; one in the air takes the speed of the air about it, which behind the car
  goes along with it, rolls outward and rises, flutters as it turns over, falls at under a metre a second,
  skips where it lands still going, falls back from a wall, and lies again; a breath of wind moves one
  now and then. The ground is the road of the car's own map (`roadbed_road`) over Google's tiles, else
  the land's heights. `src/leaves_draw.c` writes their corners to GPU memory every frame, twice over, and
  draws them after the car with `src/shaders/litter.vert` and `litter.frag`: each a shape of four corners
  cut to a leaf's outline, yellow to rust and a few green, one that lies drawn 20 cm nearer the camera
  along the eye's own line, as the road the car is given is never quite where the ground is drawn. They
  are objects of the app's own laid over the tiles, which Google's policies allow, and none on the
  street's photographs. `tests/host_test.c` drives a car along a road through them.
- `src/cams.c`: the public cameras by the road and the water, with no xsdk call in it: each owner's list as
  its server sends it, every one in its own shape (Queensland's roads and floods, New South Wales's roads
  and waterways, Hong Kong, London, Finland, British Columbia, Iowa, California's twelve districts,
  Washington's highways in two pages of a thousand, Oregon's, the U.S. Geological Survey's by its rivers,
  the City of Surrey's, Iceland's roads and the buoys' at sea, 28 lists and 12,800 cameras or so), read
  into one table of 16,000 at the most, each a place, a name and the address of a still, of a stream, or
  of both; the marks as corners for `plane.vert`, which draws the aircraft too, with `spot.frag`, blue,
  or red for a camera that streams video; which
  marks are near the frame's middle; and the sums that fit a picture into a box. `src/cams_loader.c` has
  three threads: one fetches the lists, Australia's first; one keeps the picture of the one camera
  watched, its still asked for again as often as its owner makes a new one, and where the camera has a
  stream, that (below); the third decodes. `src/cams_draw.c` holds the marks and the picture as a texture,
  twice over, written to the one no queued frame reads, the stills' marks from the vertices' first place
  and the streams' from their last, so each kind is drawn in its colour, the red over the blue;
  `src/globe.c` draws the picture with
  `feed.frag`. `src/main.c` (`cams_frame`): the cross at the frame's middle resting 0.3 s on a mark opens
  its picture at the right, over the buttons' lines; A, while the cross is on it, fills the frame with it,
  and B goes back; a camera with no picture to give leaves A to the car (`feed_opens`); the
  owner is named with the picture, as each asks. Nothing of any camera is kept on disk.
  **The pictures are asked for under a name of their own** (`PICTURES_NAME`, `http_name`): New South
  Wales's picture server answers a client whose name has "curl" in it, or isn't of the shape
  `Mozilla/5.0 (compatible; ...)`, with status 200 and a page that says the picture is unavailable. The
  name is the app's own in that shape and no browser's.
  **The six lists added last are stills only,** each asked for as any client may: a camera of the USGS's
  that its list marks hidden is left out, as is one of Washington's that is Oregon's by the border; a
  buoy's picture is six views side by side, 2,880 by 300, of which the first is shown
  (`cams_view_width`). **Left out, and why:** no further Australian source was found that anybody may
  read: Victoria's wants a key, Western Australia's list is retired, Tasmania's sits behind a check for
  browsers, and none was found of the Northern Territory's or the ACT's. Singapore's and
  New Zealand's GeoNet's were left for their terms, and the lists of a dozen more (New Zealand's roads,
  Delaware, Missouri, South Carolina, South Dakota, Montana, Spain's, Madrid's, Kentucky's) say nothing
  of whether others may show them, so they aren't shown.
- **A camera's live video** is HTTP Live Streaming of H.264, where an owner streams openly: Iowa's and
  California's cameras and New South Wales's waterways'. No open list
  of live video of Australia's roads was found, only of stills, so most of Australia's cameras are stills
  that their owners make anew every minute or few. `src/hls.c`, with no xsdk call and no library in it,
  reads the playlists (a stream's variants, then a variant's last few segments) and takes a segment apart,
  an MPEG transport stream or a fragment of an MP4, into the access units it holds, a picture that comes
  in several PES packets put together again, every length held
  against what is left of the file. `src/video.c` is FFmpeg's H.264 decoder behind the few calls the app
  needs (`video_decode`, `video_to_argb`, `video_sum`); `src/video_port.c` gives FFmpeg the `times`
  that xsdk's C library lacks. In `src/cams_loader.c` the picture's thread follows the stream (the page,
  the playlists, then each new segment, joining two before the newest, four pieces or 8 MB queued at the
  most) and the third thread, on hardware thread 3, decodes and shows each picture when the stream's own
  clock has it due; over three seconds behind it decodes key frames only. The still shows first, and
  again when a stream has stalled for eight seconds, has ended, is encrypted or is refused. **What it
  doesn't take:** byte ranges, discontinuities, a changing init file, low-latency parts, sound, anything
  but H.264. As it starts the app decodes two seconds of an Iowa camera that are built in
  (`tests/video/iowa_*.mp4`) and checks the pictures' sum against the build machine's
  (`VIDEO_SAMPLE_SUM`): read that check's line and `video:` and `cams: video from ...` in the log before
  anything else about video. `tests/video_test.c` runs the same code on GitHub's machine, plain and
  under the sanitizers, on Iowa's and Caltrans's samples, and on one segment of a waterway camera that
  the build fetches as it runs, if one is up (`check_live`, `VIDEO_LIVE`). **New South Wales's waterway
  cameras** are the only live video of Australia here: 23 of them, 21 up when looked at, each a player
  page of CoastalCOMS's that names a stream of 1920 by 1080, four to eight pictures a second, a key frame
  every seven or eight, in segments of 10 s or so and 2 to 6 MB. GitHub's machine takes 16.6 ms over one
  of their pictures and 10.8 with the blocks' edges left unsmoothed (`video_quick`); the console, 32
  times slower by its own check, would take a third of a second and more, so of a video wider than
  1,280 only the key frames are decoded, from the first picture on, and the screen says "a picture a
  second or so" (`CamsFeed.sparse`). A segment has to arrive whole before its first picture shows.
- `src/traffic.c`: the traffic, with no xsdk call in it: cars, vans, trucks and buses on the roads about
  a place and people beside them, 56 vehicles and 72 people at the most. None of it is anybody's data:
  the roads are the little map's window of OpenStreetMap's (`src/minimap.h`), and what goes along them is
  made up, the same each time for a seed. A vehicle keeps to its side of a road's line, the left where
  the country drives on the left, goes as fast as the road's kind, slows for a corner and for whatever is
  before it, the driven car too, stops behind it, and is gone at a road's end; people keep a little past
  a road's edge on either side and turn back at its end; there are more by day and in a town. Its
  heights come from a callback: over Google's tiles the road of the car's own map or the finest mesh's
  grid, else the land's. `src/main.c` (`traffic_update`) shows all of it about a driven car and, about
  the place looked at, from under 600 m; none on the street's photographs.
- `src/fleet.c`: the vehicles and the walker as the build made them, `fleet.bin` (`src/fleet.h` has the
  format, "WGF2"), with no xsdk call in it. `tools/fleet.c` makes it on GitHub's machine from the Open
  Source Robotics Foundation's Gazebo models, a hatchback, an SUV and a coach (CC BY 3.0), and Open
  Robotics's box truck (CC BY 4.0), which is drawn at two sizes as a van and a truck: each turned to the
  car's axes at its kind's size, its body, its two front wheels and its rear wheels apart, a vertex five
  words, its pictures DXT1 with marks beside them, red where a picture is paint (kept grey, to take one
  of twelve colours), green glass, blue a rear light. **The people are one man,** Open Robotics's "Male
  visitor" (CC0): a COLLADA mesh of 1,470 polygons on a skeleton of 31 joints with a walk of one stride
  and no way forward in it. The app has no skeletons, so the tool reads the file (the mesh, the skin's
  weights, the joints' matrices at 27 moments), works the mesh out at 24 moments of the stride, each
  standing on its lowest point, with normals of its own, and those 24 poses go into the file, the same
  triangles for each; it measures the stride by a foot that is flat on the ground, 1.09 m, which the
  traffic is told for each look at its height (`traffic_set_strides`) so that nobody's feet slide, and
  a walker goes 0.85 to 1.2 strides a second; and it fails the build
  if what it read isn't somebody upright who walks along z. The walker's marks are what they wear: red
  the shirt, green the hair, blue the shorts, found by where in the picture they are and by colour, each
  kept grey. `fleet_walker_look` gives each of 240 looks a shirt, shorts, hair, a shade of skin and a
  height, 0.90 to 1.06 of the model's. `src/traffic_draw.c` holds all of it in GPU memory and draws with
  `src/shaders/fleet.vert` and `fleet.frag`: the shadows' sheets, then each model's bodies and wheels
  (turned and steered within 90 m), then the people from within 450 m, each as the pose their stride has
  come to (`fleet_walker_pose`), a pose's vertices set once for all who are at it. `fleet.frag` is told
  by a constant that it draws somebody: cloth and skin mirror next to nothing and have no lamps. They
  are overlays of the app's own on Google's tiles, credited on a line apart, which stays when X hides
  the text. **What it can't do:** over Google's tiles a vehicle or a walker shows only where a fine
  mesh's height is known; everybody is the same man in other colours, all in long shorts; a pose follows
  the last with no blend between, 24 to a stride; and nobody waits to cross a road.
- `src/atlas.c`: the borders and the names, with no xsdk call in it: the file `tools/atlas.c` makes of Natural
  Earth's GeoJSON on GitHub's machine, built into the `.xex` (`src/atlas.h` has its format); each piece of a
  border as a ribbon of four vertices that hold both its ends, which `src/shaders/line.vert` widens across the
  line in pixels, fades toward the horizon and puts away when past it, and `line.frag` draws light with a
  dark edge, the borders kept three times over, good to 150 m, 1.5 km and 12 km, and the one drawn that
  suits the camera's height, as from far out the finest are tens of thousands of ribbons under a pixel long;
  and the names a view shows, more of them the closer the camera, the weightiest first, none over
  another nor over the app's text, which `src/main.c` writes with xsdk's text. Under Google's tiles a place has
  another latitude on the app's sphere, so both take which sphere is drawn. `src/globe.c` holds the ribbons
  in GPU memory and draws them over the clouds; D-pad down hides them and the names.
- `src/http.c`: libcurl for every thread that asks the network anything, and a watch of them all: when nothing
  arrives for some seconds though requests wait, it logs so and tries what still works, the server's name, a
  bare connection to it and the router, so the log says where a silence was; each request that fails is
  logged with how far it got, under its server's name and nothing more of its address; and the screen says
  when the network has gone silent. `src/net.c`: a thread that asks the time
  over plain HTTP and fetches the clouds over HTTPS, so no frame waits for the network. `src/threads.c` puts each
  thread on a core. `src/image.c` decodes pictures with stb (`third_party/stb`).
- `src/forecast.c`: the forecast, with no xsdk call in it: reading the server's answer (DAP2, big-endian), the
  value at a place and a moment, each step painted as a map for the globe, and the colours. `src/weather.c` fetches
  it on a thread, a field after another, from `cache/wx/` beside the `.xex` or from PacIOOS, gzipped
  (`src/gzip.c`), and again when the next three hours start: 22 steps, from 12 hours before the three
  hours it was asked in to 51 after, so the timeline's hours are all there. `src/globe.c` holds each step
  as a texture and
  `src/shaders/globe.frag` paints the field between the two steps about the moment shown.
- `src/cloudcast.c`: the clouds of the hours the satellites have no picture of, with no xsdk call in it.
  NOAA's GFS has how much of the sky is low, middle and high cloud, every three hours, and UCAR Unidata's
  THREDDS server gives it by OPeNDAP (`grib/NCEP/GFS/Global_onedeg/Best`), which takes steps by their
  number and not their time: what the times count from is in the dataset's text (its DAS), the times in
  a small answer of their own, and a layer of 22 steps of 181 by 360 places is 5.5 MB, 1.4 gzipped. The
  three layers of a place make one value such as the satellites' map has (`cloudcast_value`): low cloud
  alone none, as that map, which is of how cold a cloud's top is, hardly has it, and it only thickens what
  is over it; middle cloud alone a thin deck and high cloud alone a little more; all three, a front or a
  storm, three quarters of the way to full cloud. By the sample that is cloud over half the sky. With a
  third for low cloud and nothing taken off, the model's sky had a veil over 85% of it, three times the
  satellites' cloud (`previews/preview_model_0.jpg` of build 4181139). A moment's map is made between the two
  steps about it and wrapped onto a cube of 128 texels a side by a table worked out once
  (`cloudcast_cube_fill`), a face's outermost texels holding the value at its very edge
  (`cloudcast_texel_toward`): the console reads no face across into the next, and with each face half a
  texel short of the edge a straight line lay across the sky where two met.
  `src/weather.c` fetches the layers on the forecast's thread after its fields,
  a request each, and keeps the maps as `cache/wx/clouds.gfs`. `src/main.c` (`follow_cast`,
  `follow_clouds`) makes the cube again when the moment shown has moved a quarter of an hour, and
  `src/globe.c` holds it twice over (`globe_set_cast`), written to the one no queued frame reads;
  `cloud.frag` is told the size of the map it reads (`map` in its constants), and the ground's shadows
  read the same cube. The satellites' picture shows while the clock stands within an hour and a half of
  now; past that, and while the hours play, the model's: the one fades out before the other fades in,
  no clouds show for an hour nobody has any of, and a line by the timeline says whose they are. The
  model's are the big systems, fronts, storms and clear spells, a degree a cell with the app's billows
  on them: no single cloud of them is a real one. `tests/gfs/` has a step of each layer as the server
  sent it, which `tests/host_test.c` reads and the previews draw (`preview_model_<n>.jpg`).
  **The timeline** (`src/shaders/timeline.frag`; `timeline_place` and `draw_timeline_text` in
  `src/main.c`) is a bar at the bottom centre, 12 hours back to 48 on, a mark every three hours: white
  about now, where the satellites' picture is, blue where the model's clouds are held, and the moment
  shown in yellow. Start plays the hours from where the clock stands, three of them a second, and
  round again from 12 hours back. From the car it shows only while the clock is away from now.
- `src/guard.c`: the guard against the app stopping without a word, with no xsdk call in it: what a frame
  that stands still calls for, which faults are the app's own, what a run that the guard starts again takes
  with it, and the record a run keeps of itself. `src/guard_watch.c` is the part on the console. A handler
  for faults, set as xsdk's probe found the kernel takes one (`RtlSetVectoredExceptionHandler`, ordinal
  0x36D): for a fault in the app's own code it logs the code, the address and the return addresses up the
  stack, then starts the app again; one in the kernel's code or XAM's is logged and passed on, as they may
  catch their own. A thread on the drawing thread's other hardware thread watches the frames, which
  `src/main.c` marks stage by stage (`guard_mark`): one that stands for 3 s is logged with its stage,
  and at 10 s the app is started again; an app that takes 45 s to end is ended. Starting again is
  `XamLoaderSetLaunchData` and `XamLoaderLaunchTitle` on `game:\default.xex`, with the GPU and the
  display as they are, and nothing that asks for memory or a lock, as the thread that stopped may hold
  one. The next run reads what was carried (`GuardCarry`, launch data): why the run stopped, and the
  view, what was on and the car, which it goes back to; a second stop in a row within two minutes brings
  back only the place, from high up, a third none of it, and after the third the app ends rather than
  start again. Nothing is ended or started under the open Guide, which hangs the console. Every 5 s the
  watch writes the run's record, `guard.dat` beside the `.xex`: how far in, the stage, free memory, what
  was on screen. A run that finds a record that never ended, or that the guard started, says so in the
  log and adds the line to `guard.log`, which stays from run to run and `mac/log.sh` prints the end of.
  **To try it:** both shoulder buttons held with both sticks clicked for a second is a store to no
  address; with Start held too, a frame that never ends. Either should bring the app back by itself.
  The build keeps `symbols.txt` on the release beside the `.xex`, `nm`'s list of where each function
  starts, for the addresses a fault's lines give (`mac/symbols.sh` names the function an address is in; the
  code is from 0x829B0000 up as this is written), and lists the functions that take the most stack
  (`mac/build-log.sh "stack frames"`), as a stack that runs out hangs the console past any handler: the
  largest is 10 KB, of a thread's 1 MB.
- `src/shot.c`: screenshots, written beside the `.xex` (see "The console is the real test").
- `assets/`: the day and night maps and the whole Earth's heights, built into the `.xex` with `#embed`;
  `assets/README.md` says where each came from
  and whom to credit. Anything the app shows from someone else's data is credited on screen and in `NOTICES.txt`.
- `tests/host_test.c`: checks of everything that needs no console, compiled and run by the build on GitHub's own
  machine before the app is built, with a sample of the forecast server's answer beside it. Code that touches no
  xsdk call belongs where this can test it.
- `tests/preview.cc`: draws a few frames with the app's own shaders, compiled as C++ on GitHub's machine, and
  the build publishes them beside the `.xex` (see "The console is the real test"). The buildings it draws as
  the console does, triangle by triangle, from the tile `tests/osm_sample.pbf.gz`, and fails the build if
  `city.vert` puts a vertex anywhere but where the sphere has its place, or if a part left undrawn as out of
  the view has a vertex in the frame. The land it draws as the console does too, in frames of its own: each
  patch through `tile.vert` with its relief, from the tiles of heights the build fetches for those frames
  (`preview --wants` says which), and it fails the build if `tile.vert` puts a vertex anywhere but where the
  land has it. The borders it draws through `line.vert` and `line.frag` with the names over them, and fails
  the build if a ribbon is anywhere but on its line, on either sphere. The car it draws through `car.vert`
  and `car.frag` in frames of its own, on level ground under an empty sky, and fails the build if a vertex
  is anywhere but where the car's place and its axes have it, a wheel's as it has rolled and is steered, if
  the car isn't red by day, or if its lamps aren't lit by night. The street it draws through `street.vert`
  and `street.frag`, from four of Mapillary's photographs of one spot and one of the next (`tests/street/`),
  and fails the build unless, seen from a photograph's own camera, the frame is the photograph as its lens
  saw it, whatever the mesh's shape, and so again at the end of a glide to the next. The yellow lines it
  runs through `road.vert`, and fails the build unless every corner of a ribbon is on its piece, its width
  across, a piece that goes behind the camera cut off and not put away, and every depth a little nearer
  than the ground's. The aircraft it draws through `plane.vert` and `plane.frag`, a made-up sky of 7,000
  (`preview_air_<n>.jpg`), and fails the build unless each picture's middle is where its aircraft has flown
  on to, its nose the way it goes, and only those the Earth hides are put away. The traffic it draws through
  `fleet.vert` and `fleet.frag`, a street of the vehicles with people on its footpaths
  (`preview_traffic_<n>.jpg`), and fails the build unless every vertex of a vehicle, a turned wheel's too, and
  of a walker at their own height is where its place and axes have it, a red car is red by day and the
  lamps are lit by night. The aircraft's models it draws through the same two shaders, a sheet and a slice
  of depth each as the console has them (`preview_models_<n>.jpg`: the thirteen in rows, an airliner and a
  light aircraft close, a sky as the app chooses and sizes them, and the thirteen by night), and fails the
  build unless every vertex is where its aircraft's place and axes have it, every one wanted shows, and
  the night's are lit, and less than the day's. The shaders it takes, `cloud.frag`,
  `globe.frag`, `atmo.frag`, `over.frag`, `tile.vert`, `city.vert`, `city.frag`, `line.vert`, `line.frag`,
  `car.vert`, `car.frag`, `street.vert`, `street.frag`, `road.vert`, `plane.vert`, `plane.frag`, `fleet.vert`
  and `fleet.frag`,
  keep to what GLSL and C++
  both take:
  of swizzles only `.xy`, `.zw`, `.xyz` and `.rgb`, read and never stored to.

### What this app adds to the build

The template's toolchain release holds neither glslang nor an HTTPS library, and this app needs both, so its
`build.yml` builds them itself, the user having agreed to that over a new toolchain release:

- **glslang** (xsdk's `glslang-xenon`), for `xsdk_add_shaders`, built as xsdk's `docs/GETTING_STARTED.md`, section 4,
  says and copied to `/opt/xsdk/xsdk-gcc/bin/glslang`, where xsdk's CMake looks for it.
- **libcurl on Mbed TLS** (xsdk's `curl-xenon` and `mbedtls-xenon`), built for the console by `deps/CMakeLists.txt` and
  gathered, with curl's headers and Mozilla's certificate roots, in `/opt/xsdk/cache/deps`, which the app's
  `CMakeLists.txt` takes as `APP_DEPS`. Both are compiled with Mbed TLS's locks (`MBEDTLS_THREADING_C` on
  pthreads), which the ports leave out and an app with many threads can't do without ("TLS is used from
  many threads", below).

- **The borders and the names**, `atlas.bin`: five of Natural Earth's GeoJSON files at the tag in
  `build.yml`'s `env`, fetched from GitHub and kept in the Actions cache, made into one file by
  `tools/atlas.c`, compiled and run there, in `/opt/xsdk/cache/atlas`, which `CMakeLists.txt` takes as
  `APP_ATLAS`. Nothing of Natural Earth's is in the repository.
- **The car**, `car.bin`: Khronos's sample model "Car Concept" at the commit in `build.yml`'s `env`
  (`CAR_MODEL_SHA`), its glTF, its 9 MB of vertices and four of its pictures fetched from GitHub and kept in
  the Actions cache, made into one file by `tools/car.c`, compiled and run there, beside `atlas.bin`. The
  tool fails the build if what comes out isn't a car. Nothing of the model is in the repository, and its
  pictures of the Khronos logo, which its licence leaves out, are never fetched.
- **The traffic's vehicles and the walker**, `fleet.bin`: three models of one commit of
  `github.com/osrf/gazebo_models` (`FLEET_MODELS_SHA`) and two of fuel.gazebosim.org, each file held to its
  SHA-256 (`tools/fleet.sha256`) and kept in the Actions cache, whose key's last number goes up when a file
  is added; made into one file by `tools/fleet.c`, compiled and run there, beside `atlas.bin`. Nothing of
  the models is in the repository.
- **The aircraft's models**, `hangar.bin`: thirteen binary glTFs, of one commit each of four repositories
  on GitHub (`HANGAR_AMVLAB_SHA`, `HANGAR_ZUUJIS_SHA`, `HANGAR_VIEWER_SHA`, `HANGAR_SKYDECK_SHA`),
  each held to its SHA-256 (`tools/hangar.sha256`) and kept in the Actions cache;
  made into one file by `tools/hangar.c`, compiled and run there, beside `atlas.bin`. Nothing of the
  models is in the repository.
- **The car's sounds**, `sounds.bin`: seven recordings of an engine and one of a hit, of one commit of
  `github.com/stuntrally/stuntrally3` (`SOUNDS_RALLY_SHA`), and two files of opengameart.org, each held to
  its SHA-256 (`tools/sounds.sha256`) and kept in the Actions cache; made into one file by
  `tools/sounds.c`, compiled and run there, beside `atlas.bin`, which fails the build if an engine's
  recording doesn't repeat at the speed its name gives or a loop's end steps to its start. Nothing of the
  recordings is in the repository.
- **FFmpeg's H.264 decoder**, for the cameras' video: FFmpeg at the tag and commit in `build.yml`'s `env`,
  built by `deps/ffmpeg.sh` twice, for the console (`/opt/xsdk/cache/video`, which `CMakeLists.txt` takes
  as `APP_VIDEO`) and for GitHub's machine, which tests it; the decoder alone, no threads, LGPL 2.1 or
  later, its licence in `NOTICES.txt`. `FFMPEG_ALTIVEC` is `disable`: FFmpeg's AltiVec code has the
  instructions that multiply and sum whole numbers, which xsdk's compiler has as ones the console's CPU
  lacks, so the decoder is plain C until a run has shown the other to work.
- **The heights of the land the previews show**, a few megabytes of Terrain Tiles fetched from Amazon as the
  app fetches them, and kept in the Actions cache from one build to the next.

The first two are each pinned to one commit in `build.yml`'s `env` and kept in the Actions cache, so only the
first build after a
pin changes pays for it, a few minutes. Nothing of this is in the template, and none of it is ever built on the Mac.

### What the console has taught so far

- **HTTPS checks certificates against the console's clock.** `src/net.c` asks the time over plain HTTP first and logs
  how far the console's clock is from it; a clock far out fails every HTTPS request.
- **Shaders are GLSL 4.50 through xost, a subset** (xsdk's `docs/PITFALLS.md`, "xost's GLSL subset", and
  `xenos-toolchain/docs/xsc.md`): angles for `sin` and `cos` within -pi to pi, no `atan` of two arguments, no bitwise
  operations, 64 registers a shader. A fetch in a loop keeps registers for as long as the loop is unrolled:
  `cloud.frag` with ten steps of four fetches needed 72 and xost refused it; eight steps of three fit.
  `tile.vert` has none to spare: keeping its `pow` in a variable to use twice took it to 69, so anything
  more that the ground's light needs is worked out in `globe.frag`.
- **A thread starts on its creator's hardware thread** (xsdk's `docs/GUIDE.md`), so every thread the app starts moves
  itself off the drawing thread's core with `threads_move` (`src/threads.h`).
- **Close to the ground, floats run out.** A position on the unit sphere in floats is good to half a metre, so the
  ground is drawn from the camera: `src/tiles.c` works out each tile's middle from the camera in doubles, and
  `src/shaders/tile.vert` adds each vertex's small step from that middle. `tests/host_test.c` holds the arithmetic to
  the sphere.
- **A FATX folder is kept small:** each tile cache puts a square of 64 by 64 tiles in a folder, 4,096 files at
  most.
- **NOAA's clouds map has a white line down its first columns,** at 180 west, and white where no satellite
  sees; `clouds_clean_map` takes both out before anything is made of the map.
- **xsdk draws at most 65,535 indices a call,** and the middle of an old city is 2,000 buildings a tile: a
  mesh is made in parts of at most 16,384 vertices (`src/city.h`), each drawn by itself with 16-bit indices.
  A tile of a real city, `tests/osm_sample.pbf.gz`, is what showed a single part to be far too few.

- **A tile's mesh is a glTF, whose world has y up; the tiles' boxes are in the Earth's own axes, z up.** Whoever
  draws 3D Tiles turns the glTF's world (x, y, z) to (x, -z, y); Google's matrix in each file is the turn back.
  The first build left that out, so the camera chose the tiles for the place it looked at and they were drawn a
  quarter turn away, the Earth lying on its side and nothing sharpening where one looked. `tests/host_test.c`
  now holds a real tile's mesh to its own box.
- **Six TLS handshakes at once, at start-up, were too many:** four went unanswered for 13 s until Google hung
  up. `src/earth_loader.c`'s threads make their first connection one after another.
- **Google's tiles are light for the console:** 100 tiles of 19,000 triangles drew at 58 frames a second with the
  clouds on, and 500 meshes from far out took 18 MB.
- **Requests to Google go silent together, 12 to 16 s at a time, with the link up; the link looks to be Wi-Fi.**
  Its bits are 0x21, active with none of a cable's speeds. Build 11ed853's run heard nothing from any server from
  14 s in to 60. Build 94e9d2c's watch then looked during five such silences in its first two minutes, and each
  time found Google's name in milliseconds, made a bare connection to it in 0.02 s and had the router's answer
  in 0.001 s, while six requests heard nothing: tile sets stopped part of the way and new connections never
  finished TLS. Each silence ended the second the stopped transfers were given up and their connections
  closed, and after 135 s there were no more in three minutes, 1,700 files. So it isn't the link dropping, and
  what holds the sockets isn't known: a transfer that has stopped seems to hold the others up until it is
  closed. libcurl's own count of a stall is of the speed over five seconds, so its 8 s were 14 to 18;
  `src/http.c` now gives a quick request up itself, 6 s after its last byte. From the Mac, with Aurora on screen,
  the console also stopped answering FTP for 140 s once and for 10 s once. When tiles don't come, read the
  watch's lines first (`http: ... nothing has arrived for ...`), before the code that chooses tiles.
- **Four of a run's first six TLS handshakes never finish,** in every run, and aren't given up at their 8 s
  either: they end 21 to 30 s later when Google hangs up, about when the clouds' map has been made ready, which
  takes one thread 17 s. So their threads were not running libcurl; whether kept off their cores or in a call
  isn't known. The watch now logs a request whose thread libcurl hasn't had a turn on for 4 s.
- **A tree of 60,000 tiles filled in a minute over a city,** its 10 MB of names first, at 195 bytes a tile, and
  starting again threw away every mesh on screen: four times in five minutes. The tree is twice the size now
  and, three quarters full, forgets the tile sets no view has gone under for a while (`earth_tree_prune`).
- **Sixteen pixels of error is too coarse for a city:** from 1.3 km up its towers were spikes and slabs, with
  50 tiles drawn of 320 and 12 MB held of 96. Eight is a level finer. The pictures have one level, so finer
  still would have them shimmer: at eight a picture has two to three texels to a pixel.
- **Google's pictures are up to 512 by 1,024,** for a mesh of a city from a few kilometres up; halved to fit 512
  they were half as sharp.
- **The coarser tiles are asked for before the tile sets under them.** With the sets first, a view from far
  out asked for six of them at once, 174 KB each, and drew nothing of Google's until they came; in a silence
  that left the plain map up for a minute, which looked like a view that doesn't sharpen.
- **Memory that fills ratchets the detail down for good, unless the frame decides.** Build 4d06e35's run
  was sharp for 25 minutes; then its 144 MB were full of meshes of places left behind, a mesh that found no
  run of units free in one chunk was dropped though as much lay free in pieces, each drop asked for coarser
  tiles, and the way back waited for half the memory to be free, which a full pool never is: places
  revisited stayed coarse. Now room is made in one piece (`free_run` in `src/earth_draw.c`), and how much
  detail is asked for goes by what the frame itself draws, with a check at the end of a run.
- **The network was fine once stopped requests were given up at 6 s:** that run's 16,648 requests had 12 end in
  silence, and its 33 prunings forgot 1.1 million tiles without the tree starting again once. 340 tiles and
  570,000 triangles were the most drawn, at 60 frames a second but for 30 at 0.3 km over a city.
- **xsdk's text is one font of 10 by 20 pixels:** Latin with its accents, Greek, Cyrillic and the shapes of
  U+25A0 to U+25FF, a box for anything else, and 4,096 letters a frame at most, past 3,072 of which the CPU
  may wait for the GPU. So `tools/atlas.c` writes a name in ASCII where the font lacks a letter of it, and
  40 names are the most in a frame.

- **From a car the GPU took two refreshes over a frame,** 28 to 42 ms of waiting a frame and 19 to 30
  frames a second with 25 to 95 tiles drawn (build 62aaa28's run), and the clouds were marched over the
  whole of their frame, 7.5 ms, though from under them, looking down, no ray comes to one. Now they
  aren't; and every 15 s a frame's passes are timed one after another, the GPU waited for after each
  (`gpu: a frame's passes ...` in the log): read that first when the frame rate is the complaint.
- **The air's glow had a floor,** 6% of its blue over all the ground however near, and at the horizon
  all of it though the ground there was 300 m off: the blue haze at street level. `atmo.frag` now goes
  by how far along the ray the ground is, all of the glow from 30 km or so and a twelfth from one. The
  frame's corners are a quarter darker than its middle (`vignette.frag`), multiplied in after the air,
  under the logos and the text.

- **One thread for the street's list and its photographs was far too few.** Build 267c556's run went 19
  photographs on in 115 s and waited 2,256 frames for them: the one thread asked the list again every 10 m,
  1 to 4 s an answer, between a photograph's files, while Google's loader wanted 1,400 to 1,900 tiles for a
  view along the street. Now the list has two threads of its own and is asked once for 300 m about the car, the
  photographs have three, and Google's tiles are chosen from above while the car is on the photographs.
- **Mapillary gives 2,000 photographs an answer at the most, and takes 5 ms a photograph over it.** A cell
  of 100 m in a city's middle has 1,800, 125 KB gzipped without the files' addresses and 9 s; one of 200 m
  came back cut off at 2,000, which is why the cells are 100 m. Where photographs are that many the list
  holds only the nearest cells, 12,000 photographs, and forgets the furthest for a nearer one.
  `image_ids=` gives the addresses of thirty photographs in about a second. Some photographs have a place
  and a rotation and no mesh, 4 of 60 in the sample: those can't be shown, and the way on passes them over.
- **A forward camera's photograph is only of what was ahead of it.** From its own place the frame is whole
  ahead and empty beside and behind, and with the view tipped 10 degrees down a third of that run's frame was
  empty under the photograph. So the view is level, and what is beside comes from the photographs taken
  behind: a rig's side cameras 6 m back gave a shop's front that can be read (`previews/preview_39.jpg`).
- **The console has 252 MB free before Google's blocks are taken.** The street's forty photographs took 39
  (24 now, with textures twice as wide for panoramas, take 35)
  of them, and are taken first, so that Google's pool, which takes 8 MB at a time while enough would stay
  free (`MEMORY_LEFT_MB`), leaves that whole: 15 blocks in place of 18. With the pool sized first and
  72 MB left, the street's memory left 69, and build a9fe1fe's run stopped without a word 13 s in, as the
  clouds' map was being decoded, which takes 40 MB or more for a while. With 88 left there were 93 after
  the blocks and never fewer than 58 free in a run; the yellow lines' 5 MB, taken first too, would have cost
  a block at 88, so 84 are left now, which on this console is 87.
- **A new run overwrites the log,** as xsdk opens it afresh (`FILE_OVERWRITE_IF`): a run that froze and was
  started again by hand left nothing to read. So the app keeps its own word of how a run ended,
  `guard.dat` and `guard.log` (`src/guard_watch.c`), and the status lines say how much memory is free.
- **The app freezes now and then, and a log that just stops doesn't say why.** What xsdk's docs give as
  ways to that: a fault with no handler set, which on xsdk's own console ended the title and on the
  user's may not; a stack that runs out, which hangs the console and reaches no handler
  (xsdk:docs/HARDWARE.md, "How the kernel hands a title its faults"); the GPU hanging, which
  `xsdk_present_begin` reports as `0xC00000B5`; and a drawing thread that waits for something that
  never comes. The guard answers all but the stack, and its lines say which it was: read `guard.log`
  first after any report of a freeze.
- **A view tipped to the horizon went blank, and it was the choosing, not the network.** A tile's finer ones
  took its place only once every one of them in view was held, and a level view wants a thousand more than a
  view from above (build 850d23d's run: 322 tiles drawn and 1,368 more wanted from behind the car, at 4.6
  tiles a second): so all of it fell back to a coarse tile, or to nothing where that tile, never drawn while
  its finer ones were whole, had been the first given up. Now what is held shows and the rest stands in
  (`earth_select`), and the stand-ins are kept.
- **A grid of a mesh's highest points is no ground for a car.** That run's car was stopped 8 times in 116 m,
  stood tipped on parked cars and in trees, and never came within 18 m of a photograph though 3,159 were
  known about it: the driver couldn't tell which streets had any. Hence `src/roadbed.c`, the yellow lines
  and the words on screen that say how far the nearest photographs are.
- **Mapillary's coverage tiles want the token in the address,** not in a header, which got a 403; and a level
  14 tile of a city's middle is 7 MB packed, where level 13 is 550 KB.
- **Most of Mapillary is photographs that looked one way; a street in seven has a panorama.** Of a city's
  middle, 181 of 6,715 runs were of panoramas (`is_pano` in the coverage tile, `camera_type` "spherical" or
  "equirectangular" in the list), over 15% of the ground any run went over. A panorama comes 1,024 or 2,048
  pixels wide or as it was taken, 5,760 or more, which is 50 MB decoded and more than the console has to
  spare: at 2,048 a view of it is a third as sharp as the screen. Google's own Street View is another API
  (Map Tiles, Street View Tiles: 512-pixel tiles of a panorama at six levels), which wants a key of a project
  with billing on, which the user's demo key isn't, and has no mesh to it.

- **Build ae8c236 was the first with cameras, traffic and people to run on the console.** The traffic
  and the people drew, 18 vehicles and 23 people in a frame at the most, at the 30 frames a second the
  place had without them; `fleet.frag`, the first shader here to read two DXT1 pictures at once, works.
  The decoder's check passed: a picture of 480 by 270 takes the console's plain C 16 ms, 56 at the most,
  and 2.9 ms more to make into colours, which is 32 times GitHub's machine. **No stream played in that
  run:** the five cameras watched in it were New South Wales's roads', which have
  stills only, and every still was refused, for the app's name (above).
- **A picture that A held kept A from the car.** That build held a camera's picture in its corner with
  one press of A and filled the frame with the next, and the box lay over the buttons' lines; with a
  camera that had no picture, the run's A went to a box that said "No picture" and the line that says
  "A Car" was gone, so no car was placed in 342 s. A is the camera's only while the cross is on one that
  has, or may yet have, a picture.
- **There is no satellite picture of another hour.** nowCOAST keeps its last five hourly mosaics, so
  playing the hours moved the sun and the forecast and never the clouds. NOAA's own OPeNDAP server
  (NOMADS) is retired, and PacIOOS's copy of the GFS has no cloud cover; UCAR's THREDDS has it, by step
  number only, 3 to 14 s a layer from the Mac. All three layers in one request are over `src/http.c`'s
  16 MB an answer, hence a request each.
- **Build e2c1699's run played video on the console, and stopped once at its start.** A waterway
  camera's 1080p stream showed, its key frames only, 186 ms each to decode and 291 at the most, 169
  pictures of 22 segments in 24 minutes, at 60 frames a second by the end. **Every key frame came out
  short:** FFmpeg said of each that its data ran out about macroblock row 46 to 48 of 68 (`video:
  FFmpeg's complaint ...: error while decoding MB 68 48, bytestream -24`), so the bottom third of those
  pictures was whatever the decoder made up. **A picture may come in more PES packets than one:** those
  cameras' sender has 65,490 bytes of a picture to a PES packet, and cuts a longer one into two or more
  with one time, of which only the first starts as an access unit does; every picture of theirs is longer,
  66 KB or more and a key frame 90 to 120. `src/hls.c` took each packet for a unit, gave the decoder the
  first and dropped the rest, so GitHub's machine too decoded every picture cut short, and its test passed,
  as FFmpeg makes up what is missing and says so only in the log. Now a packet whose data starts as no NAL
  unit does is more of the unit before (`ts_packet_end`), and the build holds a live segment to FFmpeg
  complaining of fewer than a tenth of its pictures; of 66 it complained of none. No run has shown it on
  the console yet: `video: FFmpeg's complaint` in the log is where to look.
- **TLS is used from many threads with no lock, and that is a crash.** The same run was started again
  by the guard 6 s in: a store to address 0xC in newlib's `_malloc_r`, called from `calloc` in
  `mbedtls_md_setup`, in `mbedtls_entropy_func`, in a reseed of the random generator inside a handshake
  (`mac/symbols.sh` on the guard's addresses). `guard.log` has two more of 23 December with return
  addresses the same distances apart. curl's Mbed TLS backend (`lib/vtls/mbedtls.c` of curl-xenon) has
  **one random generator for all connections**, with prediction resistance on, so every random number
  any handshake asks for reseeds it, which frees and makes again a hash context of the one entropy
  context; and mbedtls-xenon is built without `MBEDTLS_THREADING_C`, so nothing keeps two threads out of
  it at once. Two handshakes at the same moment free that context twice, and the heap is broken. This is
  most likely also why four of a run's first six handshakes never finish (above), and it may be the
  silences. **The fix is in this app's own build:** `deps/CMakeLists.txt` compiles Mbed TLS and curl with
  `MBEDTLS_THREADING_C` and `MBEDTLS_THREADING_PTHREAD`, xsdk's mutexes being pthreads', which puts a lock in
  the generator and in the entropy context; and the app asks Mbed TLS as it starts whether it has them
  (`net: the TLS library has its locks`, `http_locked`). No run has shown yet whether the handshakes that
  never finish and the silences go with it: read the watch's lines and `guard.log` after the next runs.

## Where to look in xsdk

Don't guess an API. Clone xsdk into a temporary folder outside this repository, as a read-only reference, at the
pinned commit, and read it there (reading needs no toolchain):

```
git clone https://github.com/xenosworks/xsdk.git "$TMPDIR/xsdk" && git -C "$TMPDIR/xsdk" checkout "$(cat .xsdk-version)"
```

- `docs/GUIDE.md`: the calls by task, in the order a title makes them. Start here.
- `docs/PITFALLS.md`: what breaks a title on the console and not on a PC. Read it before writing code.
- `include/xsdk/*.h`: every call, with a comment each. `samples/` and `tests/`: code that runs on the console.
- `samples/template/AGENTS.md`: xsdk's own rules for an assistant working on a title.
- `docs/GETTING_STARTED.md`: the build the workflows follow. `docs/PARITY.md`: what a title gets and what's missing.
  `docs/HARDWARE.md`: what each console run settled.

The rules the console enforces without a word, from those docs:

- **The CPU is big-endian.** Data made on a PC, in files or arrays, needs its byte order swapped.
- **A resolve undoes the render target, the shaders and texture slot 0.** Set them again every frame, as `src/main.c`
  does with `xsdk_gpu_set_target`.
- **GPU memory takes `volatile uint32_t` stores** or xsdk's `memcpy`; call `xsdk_gpu_invalidate` after writing it.
- **Paths are relative to `game:\`,** the folder the `.xex` was launched from, or name a drive (`game:/data/a.bin`,
  `hdd:`, `usb:`). A path starting with `/` is a kernel device path, not a POSIX one.
- **End on a button the app reads,** never by itself while the Guide may be open: that hangs the console.
  `src/main.c`'s `exit_pressed` shows how.
- **Keep big arrays off the stack** (1 MB); pace frames with `xsdk_present_begin`, not sleeps; keep 32-bit colours
  out of enums.
- Check every call that can fail and log it with its status as `0x%08X`. Code builds with `-Wall -Wextra -Werror`.

## Files on the console

- **FATX names hold 42 characters at most,** files and folders alike (xsdk's `docs/HARDWARE.md`, "Shaders compiled as
  the game asks": a 44-character name failed with `0xC0000033`). A download written as `<name>.part` leaves 37.
- **FATX takes a limited set of characters.** Keep names to ASCII letters, digits, `-`, `_` and `.`; it refuses, among
  others, `< > : " / \ | ? * + , ; =` and anything outside ASCII.
- **Apps go in `Hdd1:\Apps\<name>\`,** one folder each, the `.xex` named `default.xex`. `<name>` is the repository's
  name, which `mac/deploy.sh` reads from the git remote, so the repository's name must be a FATX name too.
- **The log is beside the `.xex`, named after it:** `Hdd1:\Apps\<name>\default.log` (`game:\default.log` to the app).
- Aurora finds the app once `Hdd1:\Apps` is among its scan paths; its file browser launches it either way.

## Shipping

`mac/ship.sh` is the whole loop: push the branch, follow the build, copy `default.xex` to the console, notify.
Commit first; only commits ship.

| Script | What it does |
|---|---|
| `mac/ship.sh [--rebuild] [--no-deploy] [ip]` | `git push`, then `watch-build.sh` |
| `mac/watch-build.sh [--rebuild] [--no-deploy] [ip]` | follows the build of `HEAD` (`--rebuild` starts a new one first), prints a failed build's log up to its first error, runs `deploy.sh` on success, notifies |
| `mac/deploy.sh [ip]` | downloads `latest`'s `default.xex`, checks its SHA-256, FTPs it to `Hdd1/Apps/<repo>/default.xex` |
| `mac/log.sh [ip]` | prints `default.log` from the console, and the end of `guard.log`: the runs that stopped or were left without a word |
| `mac/shots.sh [ip]` | fetches the screenshots the last run took into `shots/`, which git ignores |
| `mac/previews.sh` | fetches the frames the latest build drew with the app's shaders into `previews/`, which git ignores |
| `mac/build-log.sh [text]` | prints the newest build's log, or its lines that hold the text: what the build's tools and checks said |
| `mac/symbols.sh <address>...` | names the function each address is in, for the return addresses the guard logs of a fault |
| `mac/toolchain.sh [--force]` | starts and follows the Toolchain workflow (template repository only) |
| `mac/setup-keychain.sh` | once: stores the console's FTP password in the Keychain |
| `mac/setup-ion-token.sh` | once: stores a Cesium ion access token in the Keychain |
| `mac/setup-mapillary-token.sh` | once: stores a Mapillary access token in the Keychain |
| `mac/push-ion-token.sh [--remove] [ip]` | copies the Cesium ion token to the console as `ion.token`, or takes it off again |
| `mac/push-mapillary-token.sh [--remove] [ip]` | copies the Mapillary token to the console as `mapillary.token`, or takes it off again |

Aurora's FTP server only runs while Aurora is on screen, so deploy and read the log with the app closed. A running
`.xex` can't be replaced.

## The console is the real test

A build that passes on GitHub proves only that the code compiles and links. Nothing here can run the app: there is no
emulator in the loop, and Xenia has no display controller and gets much else wrong. So:

- **The user launches the app** from Aurora and says what the screen shows. Ask for a run when a change needs the
  console to settle it, and say what they should see and do.
- **The log is how you see it.** After the user leaves the app, `mac/log.sh` prints it. xsdk writes the first and
  last lines; a log without `exit: status <n>` at its end hung or crashed where it stops, or the app was left
  by the Guide or the power button. The app adds a line every 15 seconds, `app: <n> s in, ...`, with the frame
  rate, the camera's height and what it drew, so such a log still says how long the run was and how it went.
  A new run overwrites the log, so the app keeps `guard.log` too: a line for every run that the guard
  started again, with why, and for every run whose record says it never ended, with how far in it was,
  what the drawing thread was at and whether its frames were still coming. `mac/log.sh` prints its end.
- **Screenshots are how you see the picture.** The app writes a frame as `shot_<n>.jpg` beside the `.xex` when Y is
  pressed, and by itself a few seconds after it starts, after the clouds arrive, the first time the ground is
  sharp from under 300 km and from under 25 km, the first time each field of the forecast shows, and the
  first time a place's buildings all stand, and the first time the car has been driven for a few seconds;
  `mac/shots.sh` fetches them into `shots/`. Look at them before asking the user what the screen showed.
- **The build's previews are how you see a shader's look before the console does.** `mac/previews.sh` fetches
  the frames `tests/preview.cc` drew. They stand in for the GPU with plain arithmetic, so they show what the
  shaders' sums come to, not what xost or the console makes of them, nor how long a frame takes: tune a look with
  them, and still ask for a run.
- **Have the app check itself.** `src/main.c` reads its first frame back and logs `PASS:` or `FAIL:` for what it can
  tell, then `checks: <n> passed, <m> failed`. Add a check for each thing a change must get right, and make each one
  able to fail.
- A change is done when the console's log shows its checks passing and the user has seen it on the screen, not when
  the build is green.
