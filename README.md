# WeatherGuru 360

Developed by Calan Gordon Technologies.

A live weather globe for the Xbox 360: the whole Earth as it is now. The sun is where it really is, so day, dusk and
night fall where they do, with the cities' lights in the dark; the stars turn with the hour; the air glows at the
limb; and the clouds are the ones the world's weather satellites saw this hour, a layer of the air with depth to
it, lit by the sun and throwing their shadows on the ground. Come down toward the ground and it
sharpens, tile by tile of Sentinel-2 satellite imagery, until a pixel is 10 metres of the Earth, and stands up
at the land's real heights, its mountains and valleys lit by the sun; come down
further, to a few kilometres, and the buildings of the place rise from it, each as high as OpenStreetMap knows
it to be, with windows that mirror the sky by day and are lit by night, and trees stand in its woods and
parks. Over it goes the
forecast: the air's temperature, its humidity or the rain, from NOAA's GFS model, for any moment from 12 hours
back to 48 on, or played through them, with a timeline of those hours at the bottom of the screen. Away from
the present hour the clouds are that model's too, its low, middle and high cloud: the big systems as it
has them, as no satellite has a picture of an hour to come.
And over all of it lie the borders between countries and the names of countries,
capitals, towns, airports and mountains, more of them the closer the camera comes.

And there is a car. A puts it on the ground wherever the camera looks, with the camera behind it, and it
drives over the land as the land stands: with Google's tiles (below) along the photographed streets of the
place, on the road under the parked cars and the trees the photographs have on it, up its hills and off
its roofs, sliding along a wall it meets at a slant and stopped by one it meets head on. The camera is over
the car, looking down and a little ahead of it, as in the old top-down driving games, and a click of the
right stick puts it close behind the car or far behind it instead; from behind
it comes nearer rather than have a house or a tree between.

**The car is heard.** Its engine is recordings of one at seven steady speeds, played to the speed an
engine would turn at in a car going so fast, through an automatic gearbox of five gears: it rises as the
car gathers speed, drops at each change, and falls back when the foot comes off. Over it are the road
under the tyres and the wind, more of both the faster the car goes; the tyres' squeal when it is turned or
braked harder than they hold; a scrape along a wall and a thump into one; the starter when a car is
placed; and the traffic's vehicles as they pass, from the side each is on. It comes from the front
speakers and, more quietly, the back ones.

While the car is driven a **little map** shows at the bottom left, turned as the camera is, with the car's
mark at its middle: the roads about the car, wider and lighter the greater they are, the names of a few of
them written on them, the road the car is on and the part of town beside it, and an N where north is. The
roads and the names are OpenStreetMap's, so the map works anywhere on Earth. Over Google's tiles the
map's ground is those tiles seen from straight above, with the roads laid over them: Google's terms allow
no map of somebody else's beside theirs.

The **trees** of Google's tiles are lumps of the mesh with a photograph of leaves on them. From close by
each has leaves drawn about it, three layers of them standing out of the crown, each leaf with its own
outline, rib and lightness, with gaps between that show the dark of the tree inside, and they sway and
flutter in the wind. They are still Google's own mesh, where it is: Google's terms don't allow picking
objects out of the tiles and putting models of one's own in their place.

The **roads** about the car are tidied as they are drawn. What stands on a road as a low lump, a parked
car as the aeroplane saw it, is pressed down onto the road and painted the road's own grey; the road's
plain tarmac is smoothed and its lines and kerbs made sharper. Where the roads are comes from
OpenStreetMap, and the mesh stays Google's, every vertex of it. A car that is only a flat picture on the
road stays, and so does one under a tree or against a wall.

Small pieces of the mesh that **hang in the air** and touch nothing, what was left of a wire or a
lamp's arm when the photographs were made into a mesh, aren't drawn. One that stands on the ground or
touches a wall stays, and so does anything green, as a tree's crown is.

**Leaves** lie on the roads about the car, more of them along the kerbs. They rise as the car goes over
and past them, are carried along in its wake, flutter down and settle again where they land.

**Traffic** drives the roads about the place, and **people** walk beside them. Down over a town, cars,
vans, trucks and coaches keep to their side of the road, the left where the country drives on the left,
go as fast as the road's kind, slow for a bend and for whatever is ahead of them, the driven car too, and
stop behind it; there are more by day than by night and more in a town than out of it. The vehicles are
real models, made by the Open Source Robotics Foundation for its simulator: a hatchback and an SUV in
twelve paints, a box van, a box truck and a coach, with their wheels turning and steering, a shadow under
each, glass that mirrors the sky, and their lamps lit by night, the rear ones brighter under the brake.
The people are one man with a walk of his own, Open Robotics's "Male visitor", drawn as 240 people: each
with a shirt, shorts, hair, skin and height of their own, their legs and arms going as far as they have
walked. None of it is anybody's real car or person: nobody gives the world's traffic away, so the roads
are OpenStreetMap's and what goes along them is made up, and a footpath is taken to be beside every road.

The ground's photographs are sharpened where they have an edge, a kerb or a line on the road, and
smoothed where they are plain; what is bright glows a little; the colours are graded, warmer by day;
and the frame's corners are a little darker than its middle, as a lens leaves them.

| Control | What it does |
|---|---|
| Left stick | fly over the globe |
| Right stick | tip the view up toward the horizon and turn it; click it to look straight down again, north up |
| Triggers | right goes down toward the ground, left back out to space |
| A | put a car on the ground where the camera looks, and get in; A again gets out, and the car stays there |
| The cross | the small cross is the screen's middle: on an aircraft it says what is known of it, and on a camera's mark, blue for stills and red for live video, it opens that camera's picture at the right; A then fills the screen with it, and B goes back. Anywhere else A is the car |
| In the car | left stick steers, right trigger goes, left trigger brakes and then backs; right stick looks about the car, and a click of it goes through the camera's places: over the car, close behind it, far behind it; a click of the left stick turns street view on, and off again: it is off to start with. On the street photographs: right trigger goes on, the left stick held left or right takes the next turn, left trigger stops and then turns back |
| B | hide or show the clouds |
| LB and RB | go through the forecast's fields painted over the globe: temperature, humidity, rain, and none |
| Start | play the hours, from where the clock stands to 48 hours on and round again from 12 hours back; Start or the D-pad stops it |
| D-pad left and right | move the clock back and on, and the sun, the night and the forecast with it; up puts it back to now |
| D-pad down | the layers: everything; the borders and names without the aircraft; none of them |
| X | the display: the text; the text with how each source stands and the frame rate; no text |
| Y | take a screenshot (`mac/shots.sh` fetches them) |
| Back | leave, as Xbox Home in the Guide does |

The **aircraft** in the air now are on it, the whole world's: each a small yellow aeroplane that points the
way it flies and flies on along it between one word of it and the next. The world's come from the OpenSky
Network every three minutes; from under 2,500 km those about the place looked at come from adsb.lol, or
adsb.fi, every eight seconds, with each one's type and registration. The ones nearest the middle of the
screen are named, and the one under the **cross** at the screen's middle has a ring about it and its
flight, type, registration, height, speed and heading written beside it. They are of this minute, so they
show for no other hour of the timeline. All three sources are volunteers' receivers, and give their data
for use that earns nothing: OpenSky's terms and adsb.fi's say so, and adsb.lol's is under the Open
Database License.

**From under 300 km the nearest aircraft are 3D models,** 24 at the most, each the model of its type:
an Airbus A320, a Boeing 737, 787 and 747, an Airbus A350 and A380, an ATR 72, a King Air, a Cessna
Caravan, a Gulfstream business jet, a light aircraft, a helicopter and an F-16, each as long as its type
is (an A321 is the A320 drawn 44.5 m long), turned the way it flies, nose up as it climbs and leaning as
it says it does in a turn. The type comes from adsb.lol and adsb.fi, which give it for the aircraft
within 250 nautical miles of the place looked at; one with no type goes by the kind of thing its
transponder says it is, and failing that by how high and fast it flies, which is a guess. A model is
never drawn shorter than 22 to 40 pixels, as an airliner ten kilometres off would be four, so from far off
they are larger than life; come close to one, over an airport, and it is the size it is. The models are
others' work, named on screen while they show (`assets/README.md`).

**Public cameras** are on it too, 12,800 or so, each a mark where its owner says it stands, **blue** for
one that gives still pictures and **red** for one with **live video**: Queensland's and New
South Wales's roads, floods and waterways first, then Hong Kong's, London's, Finland's, British
Columbia's, Iowa's and California's, Washington's and Oregon's highways, the U.S. Geological Survey's
cameras by rivers all over the United States, the City of Surrey's, Iceland's roads, and the cameras on
NOAA's buoys out at sea. Put the **cross** at the screen's middle on a mark and the camera's
picture opens at the right, over the buttons' lines, with its name and its owner's; **A** then shows it
over the whole screen, and **B** goes back. Where a camera's owner
streams it openly, Iowa's, California's and New South Wales's waterways' along its coast (those at a
picture a second or so, as their video is 1080p, more than the console decodes in time), the
picture is **live video**: the stream is fetched piece by piece and decoded on the console, by FFmpeg's
H.264 decoder, and says "Live video" beside it. Everywhere else, which is most of Australia's, the owner
publishes a still that is made anew every so often, a quarter of a minute to five, and the app shows
each new one as
it comes: no open list of live video of Australia's roads was found, only of stills, and of the other states'
cameras none that anybody may read: Victoria's wants a key, Western Australia's list is retired and
Tasmania's sits behind a check for browsers. A stream that stops,
or is of a kind the app doesn't take, leaves the camera to its still.

**The screen.** At the top left a card has the app's name, the place looked at, the moment shown and what
the forecast says there; at the bottom left two lines say what the buttons do, the pad's four as dots of
their colours, over the lines of whose pictures and data are on screen. X goes from that to the same with
how each source stands and the frame rate, for when something doesn't arrive, to no text at all.

If the app ever stops, a fault in it or a picture that stands still for ten seconds, it starts itself again
where it was, the view and the car with it, and says so in the corner for a while; `guard.log` beside the
`.xex` keeps why, and `mac/log.sh` prints it.

It needs the console on a network with a way out to the internet for the clouds, the time, the forecast, the
satellite tiles, the land's heights and the buildings; without one it still draws the globe from the maps built
into it, and
whatever tiles, buildings and forecast it has kept. The maps are NASA's Blue Marble and Black Marble, through
NASA's GIBS; the tiles are EOX's Sentinel-2
cloudless of 2016; the clouds are NOAA nowCOAST's mosaic of the geostationary satellites' infrared pictures, and
for other hours NOAA's GFS through UCAR Unidata's THREDDS server; the
forecast is NOAA's GFS, a new run a day, through PacIOOS; the land's heights are Mapzen's Terrain Tiles, kept by
Amazon; the buildings, the woods and the parks are OpenStreetMap's, through
OpenFreeMap's tiles; the borders and the names are Natural Earth's, built into the app; the car is Khronos's
"Car Concept" by Eric Chadwick of Darmstadt Graphics Group, built into the app too, and its sounds CryHam's
(Stunt Rally 3), qubodup's and looneybits'; the time is asked of
Open-Meteo; the aircraft are the OpenSky Network's, adsb.lol's and adsb.fi's, and their models amvlab's,
Zuujis's, Sofyan Kurniawan's, SkyDeck's, Vojtech Balak's and Zsky's; the cameras are their owners',
each named with its picture; the traffic's vehicles are the Open Source Robotics Foundation's and Open
Robotics's models and the people Open Robotics's, built into the app; and the video is decoded by FFmpeg
(`assets/README.md`).

The tiles it fetches are kept in `Hdd1:\Apps\WeatherGuru360\cache\`, so a place seen once comes back at once, and
without a network; the forecast is kept there too, 13 MB of it, and shown from there until a newer one arrives. The
folder grows with every new place looked at, stops growing when the drive has less than 1 GB free, and can be
deleted at any time.

### The Google Earth view

With a Cesium ion access token on the console, the ground, the buildings and the trees are Google's
Photorealistic 3D Tiles: the photographed cities and land of Google Earth, sharpening as the camera comes down
until single houses and trees stand in 3D, from 40 m over the ground at the closest, where the photographs
are given a fine grain, as they are no sharper than 10 cm. Cesium ion's free Community account streams them,
with no Google
account and no card; it is for one person's own use, and counts 1,000 starts of the tiles a month.
They take the ground over once the camera is under 5,000 km. From further out the globe is the app's own,
where the sea mirrors the sun and the night side has its cities' lights, and Google's sea is given the
same glint of the sun below that.

1. Sign up at https://ion.cesium.com/signup, open "Access Tokens" and copy the default token.
2. `mac/setup-ion-token.sh` once: macOS asks for the token and keeps it in the Keychain.
3. `mac/push-ion-token.sh` with Aurora on screen: it copies the token beside the app, as `ion.token`.

The app says on screen that Google's tiles are on the way, and draws them once they cover the view. Choosing a
field of the forecast (LB and RB) shows it on the globe's own maps, as Google's terms keep other maps off its
tiles; putting the forecast away brings the tiles back. The borders and the names lie over Google's tiles as
over the app's own ground, an overlay Google's policies allow. Nothing of Google's is kept on the console's drive.
`mac/push-ion-token.sh --remove` takes the token off the console, and the app is as it was without it.

Google's tiles are streamed and never kept on disk, so the view sharpens as fast as they arrive: the nearer
the ground, the more of them. When nothing arrives for some seconds the screen says that the network has been
silent, and the app gives the requests up and asks again.
What has arrived shows at once, with the coarser picture standing in where finer is still to come, so a view
tipped toward the horizon is whole while it sharpens from the camera outward. Tiles are kept in 120 MB of
memory and given up only for new ones: first those the camera's place can't use, then those unseen longest.

### The street, from photographs

Street view is a mode, off when the app starts: in the car, a click of the left stick turns it on, and
another turns it off.
With a Mapillary token on the console too, the car drives through the street itself wherever somebody has
photographed it for Mapillary (https://www.mapillary.com). There it is on rails: the view is from where
each photograph was taken, with the car on the road ahead; the right trigger glides on to the next
photograph, which fades in over the last on the 3D mesh Mapillary made of what it saw, so walls and ground
shift as the car moves; holding the left stick left or right takes the next street that leaves that way,
if somebody photographed it; the left trigger, at a stand, turns back; and the right stick looks round.
The app keeps a list of every photograph within 300 m of the car and has those of the way ahead, and of
the turns off it, ready before the car is there. A forward-looking camera's picture shows only what was
ahead of it, so the rest of the view is filled from the nearest photographs that looked other ways and from
those taken just behind, which have in them the walls beside the car, and is
whole where somebody drove a 360-degree camera. Where the photographs end, where
there are none, or when the left stick is clicked, the car is on Google's ground again and drives freely.
**Lines** on the ground show which roads have photographs, from up to 6 km over them, faint where a
building is in the way: **blue** where somebody drove a 360-degree camera, so the view is whole all the way
round as in Google's Street View, and **yellow** where the photographs only looked one way, mostly ahead.
Drive the car onto one and along it and it joins the photographs by itself, a 360-degree one before any
other. While
the car is on none, the screen says how far the nearest are and which way.
A free Mapillary account gives the token.

1. Sign in at https://www.mapillary.com/dashboard/developers, register an application and copy its client
   token (the one that starts with `MLY`), not the client secret.
2. `mac/setup-mapillary-token.sh` once: macOS asks for the token and keeps it in the Keychain.
3. `mac/push-mapillary-token.sh` with Aurora on screen: it copies the token beside the app, as
   `mapillary.token`.

The photographs and the lines are their contributors', under CC BY-SA; the app names Mapillary and the
contributor on screen while they show, and keeps none of them on the console's drive.

Made from [x360-app-template](https://github.com/CalanGordon/x360-app-template), and what follows is the template's
own account of how it is built and shipped, which holds here too. This app adds three things to the template's
build,
each built once on GitHub and kept in its cache: glslang for its shaders, libcurl on Mbed TLS for HTTPS and
FFmpeg's H.264 decoder for the cameras' video,
and three files made there of other people's work and built into the app, Natural Earth's borders and names,
Khronos's car, and the traffic's vehicles and walker
(`CLAUDE.md`, "What this app adds to the build").

## How it is built: x360-app-template

A template for Xbox 360 homebrew apps built with [xSDK](https://github.com/xenosworks/xsdk), an open-source SDK that
builds `.xex` titles for the retail kernel. No Microsoft XDK and no leaked SDK material, here or in xSDK.

It is set up for a Mac that has nothing installed on it:

- **GitHub builds.** The xSDK toolchain, `libxsdk.a` and the app are compiled by GitHub Actions on `ubuntu-latest`,
  free for public repositories. The toolchain is built once and kept as a release; every later build, in this
  repository and in every app made from it, downloads it.
- **The Mac edits, pushes, watches and deploys,** with what macOS ships: git, curl, sh, osascript and the Keychain. One
  command, `mac/ship.sh`, pushes your commits, follows the build, copies the new `default.xex` to the console over FTP
  and sends a notification.

```
  Mac                         GitHub Actions (ubuntu-latest)                Xbox 360
  edit, git commit
  mac/ship.sh ── git push ──▶ build.yml: fetch toolchain release,
       │                      cmake + xSDK ──▶ release "latest": default.xex
       │◀── watch the run ───────────┘
       └── curl: download default.xex ── FTP ─────────────────────────────▶ Hdd1:\Apps\<repo>\default.xex
```

## What you need

- A Mac. git comes with Xcode or its Command Line Tools: if `git --version` asks you to accept Xcode's licence, run
  `sudo xcodebuild -license` once; if it offers to install the Command Line Tools, let it.
- An Xbox 360 that runs unsigned code (RGH, JTAG or a softmod) with the Aurora dashboard, its FTP server on, on the
  same network as the Mac.
- A GitHub account.

## One-time setup

### 1. GitHub token

git on the Mac needs a token to push, and the scripts use the same one to follow builds. Make a fine-grained one that
can reach only this repository:

1. On GitHub: your picture, **Settings**, **Developer settings**, **Personal access tokens**, **Fine-grained tokens**,
   **Generate new token** (or open <https://github.com/settings/personal-access-tokens/new>).
2. **Token name:** something like `x360 on my Mac`. **Expiration:** your choice; when it runs out, make a new one and
   repeat step 5.
3. **Repository access:** **Only select repositories**, and pick this repository. When you later make an app from the
   template, come back to this token, **Edit**, and add the new repository: the token itself doesn't change.
4. **Permissions**, **Repository permissions**, set three to **Read and write**:
   - **Contents**, to push commits;
   - **Workflows**, to push changes under `.github/workflows/`;
   - **Actions**, to follow builds, read their logs and start the Toolchain workflow.

   (**Metadata: Read-only** is added by itself.) Then **Generate token** and copy it.
5. Push once from Terminal. At git's prompts give your GitHub user name, then **paste the token as the password**:

   ```
   git push -u origin main
   ```

   macOS's git keeps it in your login Keychain (`git config credential.helper` says `osxkeychain`), so it asks only
   this once. The scripts read it from there with `git credential fill`, and never print it. Don't put the token in a
   file, a chat or a command line.

To replace a token later: `printf 'protocol=https\nhost=github.com\n\n' | git credential-osxkeychain erase`, then
push again and paste the new one.

### 2. The console's address and FTP password

```
cp mac/.env.example mac/.env
```

Put the console's address in `mac/.env` as `XBOX_IP=...`; Aurora shows it on its home screen. git ignores that file.
Give the console a fixed address in your router if you can, so it stays right.

The scripts log in to Aurora's FTP server as `xboxftp` with Aurora's default password. If you have changed the
password, which is worth doing, store it in the Keychain once:

```
mac/setup-keychain.sh
```

### 3. Build the toolchain, once

On GitHub: **Actions**, **Toolchain**, **Run workflow**. Or from the Mac, which also follows it and notifies you:

```
mac/toolchain.sh
```

It takes about an hour and publishes the release `toolchain-<xsdk short sha>`. Until it exists, builds fail with a
message saying so. It needs running again only when `.xsdk-version` changes.

### 4. Make it a template

On GitHub: **Settings**, **General**, tick **Template repository**. Keep the repository public: apps made from it
download its toolchain release.

### 5. Aurora

- **FTP server on:** Aurora's settings, under its network or FTP section.
- **Scan path:** add `Hdd1:\Apps` to Aurora's content scan paths, with a depth of at least 2, and scan. Apps the
  scripts deploy then show up in Aurora's library. Until you do, launch them from Aurora's file browser.

## The daily loop

1. Edit `src/`, and commit.
2. Ship it:

   ```
   mac/ship.sh
   ```

   It pushes, prints the build's steps as they run, and on success copies `default.xex` to
   `Hdd1:\Apps\<repository name>\` on the console. A notification says how it ended. A failed build's log, up to its
   first error, is printed in the terminal.
3. On the console, launch the app from Aurora. Leave it with B or Back.
4. Read what it logged:

   ```
   mac/log.sh
   ```

   The app writes `default.log` beside `default.xex`: its `PASS:` and `FAIL:` lines, each call that failed with its
   status, and `exit: status 0` as the last line of a clean end.

Aurora's FTP server only runs while Aurora is on screen, so deploy and read the log with the app closed.

| Script | What it does |
|---|---|
| `mac/ship.sh [--rebuild] [--no-deploy] [ip]` | push, then follow the build and deploy; `--rebuild` builds the same commit again |
| `mac/watch-build.sh [--rebuild] [--no-deploy] [ip]` | follow the build of the commit you are on, then deploy |
| `mac/deploy.sh [ip]` | copy the latest build to the console |
| `mac/log.sh [ip]` | print the app's log from the console, and what it kept of runs that stopped |
| `mac/shots.sh [ip]` | fetch the screenshots the last run took into `shots/` |
| `mac/previews.sh` | fetch the frames the latest build drew with the app's shaders into `previews/` |
| `mac/symbols.sh <address>...` | name the function each address is in, for the addresses the app logs of a fault |
| `mac/toolchain.sh [--force]` | start and follow the Toolchain workflow |
| `mac/setup-keychain.sh` | store the console's FTP password in the Keychain |

Each prints its own help with `--help`.

## Starting a new app

1. On this repository's page: **Use this template**, **Create a new repository**. Its name becomes the app's folder on
   the console, so keep it to 42 characters of letters, digits, `-`, `_` and `.`. GitHub builds it straight away, with
   the template's toolchain: no toolchain run is needed.
2. Add the new repository to your token: the token's page, **Edit**, **Repository access**.
3. Clone it, and give it the console's address:

   ```
   git clone https://github.com/<you>/<app>.git && cd <app> && cp mac/.env.example mac/.env
   ```

4. `mac/deploy.sh` puts the first build on the console; from then on it's the daily loop.
5. Make it yours: the text and the drawing in `src/main.c`; sources in `CMakeLists.txt`; and, for an app that keeps
   saves or wants its own name on the dashboard, a title ID and a name in `xsdk_add_xex` there.

`CLAUDE.md` tells an AI assistant working in the app how all of this fits together, and the rules to keep.

## Moving to a newer xSDK

`.xsdk-version` holds the xsdk commit everything is built against. To move: put the new commit's full SHA in it in
this template repository, push, run the Toolchain workflow, then push or re-run the build. Apps made from the template
follow by changing their own `.xsdk-version` to match.

## Licences

The app's start, `src/main.c`, is based on xSDK's `samples/template` and `samples/cube`, under the MIT licence
(`LICENSES/xsdk-MIT.txt`). Every build links `libxsdk.a`, which carries code from libxenon and Xenia under the 3-clause
BSD licence; the build publishes their notices as `NOTICES.txt` beside `default.xex`, and they should go with the
`.xex` wherever you share it. The toolchain release's notes say where its GPL sources are.

It also links libcurl (the curl licence) and Mbed TLS (Apache 2.0), carries Mozilla's certificate roots (MPL 2.0),
and builds in stb_image and stb_image_write (`third_party/stb`, public domain); `NOTICES.txt` holds each licence and
the credits for the maps and the live data.

Not affiliated with or endorsed by Microsoft. Xbox and Xbox 360 are trademarks of Microsoft.
