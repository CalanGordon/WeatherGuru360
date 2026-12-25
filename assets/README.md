# The maps built into the app

Each is a picture of the whole Earth, 4096 by 2048 pixels, longitude 180 west at its left edge and the north pole at
its top, fetched once from NASA's Global Imagery Browse Services (GIBS) as PNG and saved as JPEG at quality 88 with
macOS's `sips`:

```
https://gibs.earthdata.nasa.gov/wms/epsg4326/best/wms.cgi?SERVICE=WMS&VERSION=1.1.1&REQUEST=GetMap&STYLES=&SRS=EPSG:4326&BBOX=-180,-90,180,90&WIDTH=4096&HEIGHT=2048&FORMAT=image/png&LAYERS=<layer>
```

- `earth_day.jpg`: the layer `BlueMarble_ShadedRelief_Bathymetry`. NASA's Blue Marble: Next Generation, by Reto
  Stöckli, NASA Earth Observatory.
- `earth_night.jpg`: the layer `VIIRS_Black_Marble`. NASA's Black Marble 2016: NASA Earth Observatory images by
  Joshua Stevens, using Suomi NPP VIIRS data from Miguel Román, NASA's Goddard Space Flight Center.

NASA's imagery is free to use. We acknowledge the use of imagery provided by services from NASA's Global Imagery
Browse Services (GIBS), part of NASA's Earth Science Data and Information System (ESDIS).

`land_0.png` is the land's heights over the whole Earth: the tile of zoom 0 of Mapzen's Terrain Tiles in their
"terrarium" form, as Amazon keeps them (https://registry.opendata.aws/terrain-tiles), fetched once from
`https://s3.amazonaws.com/elevation-tiles-prod/terrarium/0/0/0.png` and kept as it came. `tests/land_sample.png`
is the tile of zoom 5, column 16, row 11, the Alps, which the build checks the heights' code against. Both, and
the tiles the app fetches, are credited as Mapzen asks:

* Mapzen
* ArcticDEM terrain data DEM(s) were created from DigitalGlobe, Inc., imagery and funded under National Science
  Foundation awards 1043681, 1559691, and 1542736;
* Australia terrain data © Commonwealth of Australia (Geoscience Australia) 2017;
* Austria terrain data © offene Daten Österreichs – Digitales Geländemodell (DGM) Österreich;
* Canada terrain data contains information licensed under the Open Government Licence – Canada;
* Europe terrain data produced using Copernicus data and information funded by the European Union - EU-DEM layers;
* Global ETOPO1 terrain data U.S. National Oceanic and Atmospheric Administration
* Mexico terrain data source: INEGI, Continental relief, 2016;
* New Zealand terrain data Copyright 2011 Crown copyright (c) Land Information New Zealand and the New Zealand
  Government (All rights reserved);
* Norway terrain data © Kartverket;
* United Kingdom terrain data © Environment Agency copyright and/or database right 2015. All rights reserved;
* United States 3DEP (formerly NED) and global GMTED2010 and SRTM terrain data courtesy of the U.S. Geological
  Survey.

The borders between countries and the names of countries, towns, airports and mountains are Natural Earth's
(https://www.naturalearthdata.com), which is in the public domain: "Made with Natural Earth. Free vector and
raster map data @ naturalearthdata.com." They are not in the repository: the build fetches five files of
its 1:10m and 1:50m sets at one tag of https://github.com/nvkelso/natural-earth-vector and `tools/atlas.c` makes
them into one file, built into the `.xex` (`src/atlas.h`). Natural Earth marks the borders in dispute and
takes no side; the app draws those fainter. The app names Natural Earth on screen while they show.

While it runs, the app fetches:

- the ground's satellite tiles, from EOX's `s2cloudless` layer of 2016 (https://tiles.maps.eox.at): EOxCloudless
  https://cloudless.eox.at by EOX IT Services GmbH (Contains modified Copernicus Sentinel data 2016), released under
  the Creative Commons Attribution 4.0 International License (https://creativecommons.org/licenses/by/4.0/). The app
  keeps the tiles it has fetched in `cache/s2/` beside the `.xex`, as EOX serves them, and shows that credit on screen.
- the clouds, from NOAA nowCOAST's `global_longwave_imagery_mosaic`: the longwave infrared pictures of the world's
  geostationary weather satellites as one map, hourly. A work of the United States government.
- the time, from the `Date` of an answer by Open-Meteo (https://open-meteo.com), whose weather data is under CC BY 4.0.
- the forecast model's clouds, for the hours the satellites have no picture of, from UCAR Unidata's THREDDS
  server (https://thredds.ucar.edu), its dataset of NOAA/NCEP's GFS at one degree
  (`grib/NCEP/GFS/Global_onedeg/Best`): low, middle and high cloud cover, every three hours from 12 hours back
  to 48 on. NOAA's data is in the public domain. The app keeps a map a step of it in `cache/wx/clouds.gfs`
  beside the `.xex`, and names NOAA and UCAR Unidata on screen while those clouds show.
- the aircraft in the air now: the whole world's from the OpenSky Network (https://opensky-network.org), its
  `states/all`, asked as anybody may, every three minutes, which its terms give for research and other use that
  earns nothing (Matthias Schäfer, Martin Strohmeier, Vincent Lenders, Ivan Martinovic and Matthias Wilhelm,
  "Bringing Up OpenSky: A Large-scale ADS-B Sensor Network for Research", IPSN 2014); and those within 250
  nautical miles of the place looked at from adsb.lol (https://adsb.lol), whose data is under the Open Database
  License 1.0, or from adsb.fi (https://adsb.fi) if that fails, whose open data is for personal use that earns
  nothing. All three are heard by volunteers' receivers. Nothing of them is kept on disk, and the app names all
  three on screen while aircraft show.
- the public cameras by the road and the water, each a mark on the globe where its owner says it is, and the
  picture of the one looked at, fetched from its owner as it is asked for and named on screen with it:
  Queensland's traffic and flood cameras (https://data.qldtraffic.qld.gov.au), © State of Queensland
  (Department of Transport and Main Roads), the flood cameras also its councils', CC BY 4.0; New South
  Wales's traffic cameras (https://opendata.transport.nsw.gov.au, Live Traffic NSW) and its waterways'
  cameras (Maritime), Transport for NSW, CC BY 4.0; Hong Kong's traffic snapshots, Transport Department,
  through DATA.GOV.HK, under its terms of use; London's JamCams, Powered by TfL Open Data, under the Open
  Government Licence v2.0 as Transport for London applies it; Finland's road weather cameras, Fintraffic /
  digitraffic.fi, CC BY 4.0; British Columbia's highway cameras (DriveBC), which contain information
  licensed under the Open Government Licence - British Columbia; Iowa's, the Iowa Department of
  Transportation, in the public domain (CC0); California's, Caltrans, the State's own and free to use;
  Washington's highways' ("Camera image provided by WSDOT", which lets others show its public cameras'
  pictures for information, as they are and with those words); Oregon's, TripCheck ("Camera courtesy of
  ODOT"); the U.S. Geological Survey's cameras by its rivers (https://api.waterdata.usgs.gov/nims, "Credit:
  U.S. Geological Survey", in the public domain); the City of Surrey's in British Columbia, which contain
  information licensed under the Open Government Licence - Surrey; Iceland's road cameras, the Icelandic
  Road and Coastal Administration (IRCA), its web cameras as its data service has them the moment each is
  shown, CC BY 4.0; and the buoys' at sea, the BuoyCAMs of NOAA's National Data Buoy Center, in the public
  domain. The pictures are as the cameras took them, only made smaller to fit, and of a buoy's six views
  side by side the first. Nothing of them is kept on disk.
- the forecast, from PacIOOS's ERDDAP server (https://pae-paha.pacioos.hawaii.edu/erddap), its dataset `ncep_global`:
  NOAA/NCEP's Global Forecast System (GFS) model, the air's temperature and relative humidity at 2 m and the rate of
  precipitation, every three hours from now to 48 hours on, on a grid a degree apart. Data provided by PacIOOS
  (www.pacioos.org), which is a part of the U.S. Integrated Ocean Observing System (IOOS®), funded in part by National
  Oceanic and Atmospheric Administration (NOAA) Award #NA21NOS0120091. The dataset's licence: "The data may be used
  and redistributed for free but is not intended for legal use, since it may contain inaccuracies." The app keeps
  what it fetched in `cache/wx/` beside the `.xex`, as the server sent it, and names NOAA and PacIOOS on screen.
- the land's heights, from those Terrain Tiles, zooms 1 to 11 (76 m a pixel at the equator), credited as above. The
  app keeps the tiles it has fetched in `cache/dem/` beside the `.xex`, as the server sent them, and names Mapzen
  and the USGS on screen.
- with a Cesium ion access token on the console, and then in place of the satellite tiles and the buildings:
  Google's Photorealistic 3D Tiles (https://developers.google.com/maps/documentation/tile/3d-tiles), through
  Cesium ion (https://cesium.com/platform/cesium-ion/), under the user's own account there and its terms. The
  app shows Cesium ion's logo, Google's logo and the names each tile gives for whose its pictures are, wherever
  the tiles show; it keeps nothing of them on disk; and it draws no other map on them: the borders and the
  names are an overlay of the app's own, which Google's policies for these tiles allow, credited apart from
  Google's. None of it is built into
  the `.xex` or the repository.
- the buildings, and the roads, street names and place names of the little map that shows while the car is
  driven, from OpenFreeMap's vector tiles (https://openfreemap.org), which hold OpenStreetMap's outlines,
  heights, roads and names in the OpenMapTiles schema: OpenFreeMap © OpenMapTiles Data from OpenStreetMap.
  OpenStreetMap's data is
  © OpenStreetMap contributors, under the Open Database License (https://www.openstreetmap.org/copyright); the
  OpenMapTiles schema is under CC BY 4.0 (https://openmaptiles.org). The app keeps the tiles it has fetched in
  `cache/osm/` beside the `.xex`, as the server sent them unpacked, and shows that credit on screen while
  buildings show, and beside the little map while that shows. Over Google's tiles the map's ground is those
  tiles themselves, drawn from straight above, and the roads and names lie over them as an overlay of the
  app's own, none of it made from the tiles: Google's terms keep any map of another's from beside theirs.

`tests/osm_sample.pbf.gz` is one of those tiles as OpenFreeMap sent it on 22 December 2026, the middle of Vienna
(zoom 14, column 8937, row 5681), which the build checks the buildings' code against: © OpenStreetMap contributors,
under the Open Database License, in the OpenMapTiles schema.

The car is Khronos's sample model "Car Concept", from https://github.com/KhronosGroup/glTF-Sample-Assets
(`Models/CarConcept`, at the commit `.github/workflows/build.yml` names). The model says of itself: "Asset is
CC BY 4.0 International, created by Eric Chadwick of Darmstadt Graphics Group GmbH, 2024"
(https://creativecommons.org/licenses/by/4.0/). The
build fetches it and `tools/car.c` makes of it the one file the app has built in; none of it is in the
repository. It is changed: its engine, its pedals and what is under its hood are left out; each material is
one colour with how glossy and how much a metal it is, and the model's picture of how much light reaches each
place a number at each vertex; its other pictures aren't used, nor the Khronos logo on its plates and its
wheel, which that licence doesn't cover; and the app lights it with a shader of its own. The app names the
car, its maker and the licence on screen while there is a car.

The traffic's vehicles are models the Open Source Robotics Foundation made for its simulator Gazebo. Three
are from https://github.com/osrf/gazebo_models (at the commit `.github/workflows/build.yml` names), its
"Hatchback", "SUV" and "Bus", under the Creative Commons Attribution 3.0 Unported licence
(https://creativecommons.org/licenses/by/3.0/), Copyright 2012 Nathan Koenig; the fourth is Open Robotics's
"TruckBox", version 2, from https://fuel.gazebosim.org (`OpenRobotics/models/TruckBox`), under CC BY 4.0
(https://creativecommons.org/licenses/by/4.0/). The build fetches them, each file held to its SHA-256
(`tools/fleet.sha256`), and `tools/fleet.c` makes of them the one file the app has built in; none of them is
in the repository. They are changed: each is turned to stand on its wheels at the size a vehicle of its kind
is, its wheels apart from its body so they can turn; its pictures are made smaller and packed for the GPU;
where a picture is paint its colour is taken out, so that a vehicle can be given one of twelve; the makers'
badges on the wheels are painted over; the box truck is drawn at two sizes, as a van and as a truck; and the
app lights them with a shader of its own. The app names the Foundation, Nathan Koenig, Open Robotics and both
licences on screen while traffic shows.

The people who walk are one model, Open Robotics's "Male visitor", version 2, from https://fuel.gazebosim.org
(`OpenRobotics/models/Male visitor`, by Wan Yi Seow), which its makers gave to the public domain: Creative
Commons Zero v1.0 Universal (https://creativecommons.org/publicdomain/zero/1.0/). The build fetches its mesh
and its picture, held to their SHA-256 likewise, and `tools/fleet.c` makes its walk of one stride into the
poses the app shows one after another; where its picture is a shirt, shorts or hair the colour is taken out,
so that each walker can be given their own, and the rest, which is mostly skin, is darkened for some. The app
names Open Robotics on screen with the vehicles' makers.

The aircraft near the camera are drawn as models, thirteen of them, each somebody else's. An Airbus A320, a
Boeing 737, a Boeing 787, an Airbus A350 and an Airbus A380 are from https://github.com/amvlab/aircraft-models,
the files without an airline's marks: "3D aircraft models © 2026 amvlab", CC BY 4.0
(https://creativecommons.org/licenses/by/4.0/). A Boeing 747-400, a Gulfstream G650, a Cessna 208B Caravan
and an F-16 are Zuujis's, from https://github.com/zuujis-cc0/free-game-assets-aircraft, given to the public
domain (CC0 1.0, https://creativecommons.org/publicdomain/zero/1.0/). An ATR 72-600 is by Sofyan Kurniawan,
CC BY 4.0, as https://github.com/germanengineerchris209/World-Viewer carries it. A Beech King Air is from
https://github.com/quincolson-maker/skydeck, CC0. A light aircraft is "Small Airplane" by Vojtech Balak and a
helicopter "Helicopter" by Zsky, both from https://poly.pizza under the Creative Commons Attribution 3.0
licence (https://creativecommons.org/licenses/by/3.0/). The build fetches them, each at the commit
`.github/workflows/build.yml` names and held to its SHA-256 (`tools/hangar.sha256`), and `tools/hangar.c`
makes of them the one file the app has built in; none of them is in the repository. They are changed: each is
turned to the app's axes at its kind's length; wheels and the discs of turning propellers are left out of
some; a model's picture is made no larger than 512 pixels a side and packed for the GPU, and one that has
only colours is given a picture of them; and the app lights them with a shader of its own. Which model an
aircraft is drawn as goes by the type its transponder gives, and where that gives none by the kind of thing
it says it is or by how high and fast it flies, so a model is the app's guess at an aircraft and no picture
of the one that is there. The app names the makers and the licences on screen while models may show.

The car's sounds are others' recordings. Its engine at seven steady speeds and the thump of a hit are from
Stunt Rally 3 (https://github.com/stuntrally/stuntrally3, at the commit `build.yml` names): "Engine sounds by
CryHam (Stunt Rally 3), CC BY 4.0", made with an engine simulator and not recorded from a car, and "Crash
sounds by CryHam (Stunt Rally 3) from Halleck (freesound.org), CC BY 4.0". The tyres' slide is "Car tire
squeal skid loop" by qubodup, CC BY 3.0, from https://opengameart.org, itself cut from a recording that
audible-edge gave to the public domain; the engine being started is looneybits's, from the same site, CC0.
The build fetches them, each held to its SHA-256 (`tools/sounds.sha256`), and `tools/sounds.c` makes of them
the one file the app has built in; none of them is in the repository. They are changed: each is one channel
at the rate it came in or half of it; of each engine's recording two and a half seconds are kept, cut at a
whole number of the engine's turns and faded into their own start so that they go round with no step; the
slide is made to go round likewise; the thump's high part is taken off; and the app plays each engine's
faster or slower to the speed the car's engine turns at, two at a time. The road, the wind, a scrape and the
traffic that passes are noise the app makes itself. The app names their makers and the licences on screen
while a car is driven.

A camera's live video is decoded by FFmpeg (https://ffmpeg.org; https://github.com/FFmpeg/FFmpeg at the tag
and commit `.github/workflows/build.yml` names), of which the build takes the H.264 decoder alone, libavcodec
and libavutil configured as `deps/ffmpeg.sh` has it, under the GNU Lesser General Public License, version 2.1
or later. The build compiles it from FFmpeg's own source, unchanged, and links it into the `.xex`; its
licence is in `NOTICES.txt` beside the `.xex` on every release, and this repository has everything needed to
build the app again with another FFmpeg: change the tag in `build.yml` and push. `tests/video/` holds a few
seconds of two public cameras' streams as their servers sent them, Iowa's Department of Transportation's and
Caltrans's, for the build's checks (`tests/video/README.md` says which and under what terms), and the two
seconds of Iowa's are built into the app, which decodes them as it starts and checks the pictures against
the build's.

The street photographs and their meshes are Mapillary's (https://www.mapillary.com), contributed by its users
under the Creative Commons Attribution-ShareAlike licence (CC BY-SA 4.0,
https://creativecommons.org/licenses/by-sa/4.0/), and fetched while the app runs with the user's own Mapillary
token; none is kept on the console's disk. The app names Mapillary, the licence and the photograph's
contributor on screen while a photograph shows. Five photographs with their meshes, and the server's answer
that lists them with its addresses taken out, are in `tests/street/` and `tests/street_sample.json`, for the
build's checks and previews: Mapillary images 1068009682756880, 1377839174489819, 1542896784301765,
2185371035361404 and 1685678609168815 (https://www.mapillary.com/app/?pKey=1068009682756880 and likewise), by
the contributor eliasgander, 2020, CC BY-SA 4.0, unchanged but for the size Mapillary serves them at, 1,024 pixels.
