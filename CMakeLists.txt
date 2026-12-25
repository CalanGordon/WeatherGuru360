# WeatherGuru 360, an Xbox 360 app built with xSDK. It is only ever built by .github/workflows/build.yml, on GitHub's
# runners:
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake -DXSDK_TOOLCHAIN=<prefix> \
#     -DAPP_DEPS=<where the workflow built libcurl and Mbed TLS> -DAPP_ATLAS=<the folder of its atlas.bin> \
#     -DCMAKE_BUILD_TYPE=RelWithDebInfo
#   cmake --build build
# That makes build/app.xex, which the workflow publishes as default.xex. Keep it to one xsdk_add_xex target: the
# workflow expects exactly one .xex in build/.
cmake_minimum_required(VERSION 3.25)
project(app C)

# The workflow's "HTTPS libraries" step fills this: include/curl, lib/*.a and share/cacert.pem (deps/CMakeLists.txt).
set(APP_DEPS "" CACHE PATH "Where libcurl and Mbed TLS for the console were built")
if(NOT EXISTS "${APP_DEPS}/include/curl/curl.h" OR NOT EXISTS "${APP_DEPS}/share/cacert.pem")
	message(FATAL_ERROR "APP_DEPS (\"${APP_DEPS}\") must hold include/curl/curl.h, lib/*.a and share/cacert.pem")
endif()
file(GLOB APP_DEPS_LIBRARIES "${APP_DEPS}/lib/*.a")
if(NOT APP_DEPS_LIBRARIES)
	message(FATAL_ERROR "APP_DEPS (\"${APP_DEPS}\") holds no libraries in lib/")
endif()

# The workflow's "borders and names" step makes atlas.bin of Natural Earth's files (tools/atlas.c, src/atlas.h),
# its "car" step car.bin of Khronos's sample model (tools/car.c, src/car.h), and its "traffic's vehicles"
# step fleet.bin of the Open Source Robotics Foundation's models (tools/fleet.c, src/fleet.h), its "aircraft"
# step hangar.bin of thirteen models of aircraft (tools/hangar.c, src/hangar.h) and its "car's sounds" step
# sounds.bin of recordings (tools/sounds.c, src/sound.h), in the same
# folder.
set(APP_ATLAS "" CACHE PATH "The folder of atlas.bin, the borders and the names, and of car.bin, the car")
if(NOT EXISTS "${APP_ATLAS}/atlas.bin")
	message(FATAL_ERROR "APP_ATLAS (\"${APP_ATLAS}\") must hold atlas.bin, which tools/atlas.c makes")
endif()
if(NOT EXISTS "${APP_ATLAS}/car.bin")
	message(FATAL_ERROR "APP_ATLAS (\"${APP_ATLAS}\") must hold car.bin, which tools/car.c makes")
endif()
if(NOT EXISTS "${APP_ATLAS}/fleet.bin")
	message(FATAL_ERROR "APP_ATLAS (\"${APP_ATLAS}\") must hold fleet.bin, which tools/fleet.c makes")
endif()
if(NOT EXISTS "${APP_ATLAS}/hangar.bin")
	message(FATAL_ERROR "APP_ATLAS (\"${APP_ATLAS}\") must hold hangar.bin, which tools/hangar.c makes")
endif()
if(NOT EXISTS "${APP_ATLAS}/sounds.bin")
	message(FATAL_ERROR "APP_ATLAS (\"${APP_ATLAS}\") must hold sounds.bin, which tools/sounds.c makes")
endif()

add_executable(app
	src/app_log.c
	src/assets.c
	src/aircraft.c
	src/aircraft_draw.c
	src/aircraft_loader.c
	src/cams.c
	src/cams_draw.c
	src/cams_loader.c
	src/atlas.c
	src/camera.c
	src/car.c
	src/car_draw.c
	src/city.c
	src/city_draw.c
	src/city_loader.c
	src/cloudcast.c
	src/clouds.c
	src/earth.c
	src/earth_draw.c
	src/earth_loader.c
	src/files.c
	src/fleet.c
	src/forecast.c
	src/globe.c
	src/guard.c
	src/roadbed.c
	src/roads.c
	src/roads_draw.c
	src/guard_watch.c
	src/hangar.c
	src/hangar_draw.c
	src/gzip.c
	src/http.c
	src/image.c
	src/json.c
	src/main.c
	src/mesh.c
	src/map_loader.c
	src/leaves.c
	src/leaves_draw.c
	src/minimap.c
	src/minimap_draw.c
	src/motor.c
	src/net.c
	src/shot.c
	src/sound.c
	src/sound_out.c
	src/stb_impl.c
	src/street.c
	src/street_draw.c
	src/street_loader.c
	src/sun.c
	src/terrain.c
	src/terrain_loader.c
	src/threads.c
	src/tile_loader.c
	src/tiles.c
	src/traffic.c
	src/traffic_draw.c
	src/weather.c
)
set_target_properties(app PROPERTIES C_STANDARD 17 C_EXTENSIONS ON)
# -fstack-usage writes how much stack each function takes beside its object file, which the build lists the
# largest of: a stack that runs out hangs the console, and no handler can catch it (src/guard_watch.c).
target_compile_options(app PRIVATE -Wall -Wextra -Werror -fstack-usage)
# Other people's headers: no warnings from them.
target_include_directories(app SYSTEM PRIVATE third_party/stb "${APP_DEPS}/include")
# libcurl is static.
target_compile_definitions(app PRIVATE CURL_STATICLIB)
# xsdk's link rule puts these in one group with libxsdk.a and newlib, so their order doesn't matter.
target_link_libraries(app PRIVATE ${APP_DEPS_LIBRARIES})

# stb's code isn't this app's, and warns under -Wall -Wextra; the last option wins.
set_source_files_properties(src/stb_impl.c PROPERTIES COMPILE_OPTIONS "-w")
# The maps, the certificate roots, the atlas, the car and the traffic's vehicles are built into the .xex with
# #embed (src/assets.c).
set_source_files_properties(src/assets.c PROPERTIES
	COMPILE_OPTIONS "--embed-dir=${APP_DEPS}/share;--embed-dir=${APP_ATLAS}"
	OBJECT_DEPENDS
		"${CMAKE_CURRENT_SOURCE_DIR}/assets/earth_day.jpg;${CMAKE_CURRENT_SOURCE_DIR}/assets/earth_night.jpg;${APP_DEPS}/share/cacert.pem;${APP_ATLAS}/atlas.bin;${APP_ATLAS}/car.bin;${APP_ATLAS}/fleet.bin;${APP_ATLAS}/hangar.bin;${APP_ATLAS}/sounds.bin;${CMAKE_CURRENT_SOURCE_DIR}/tests/video/iowa_init.mp4;${CMAKE_CURRENT_SOURCE_DIR}/tests/video/iowa_segment.mp4")

# GLSL goes through glslang and xost's compiler into app_shaders.h (src/globe.c). The workflow builds glslang, which
# the toolchain release doesn't hold, and puts it where xsdk looks for it.
xsdk_add_shaders(app
	src/shaders/atmo.frag
	src/shaders/atmo.vert
	src/shaders/bar.frag
	src/shaders/bar.vert
	src/shaders/car.frag
	src/shaders/car.vert
	src/shaders/street.frag
	src/shaders/street.vert
	src/shaders/timeline.frag
	src/shaders/panel.frag
	src/shaders/plane.frag
	src/shaders/plane.vert
	src/shaders/spot.frag
	src/shaders/city.frag
	src/shaders/city.vert
	src/shaders/cloud.frag
	src/shaders/earth.frag
	src/shaders/earth.vert
	src/shaders/earth_road.vert
	src/shaders/feed.frag
	src/shaders/fleet.frag
	src/shaders/fleet.vert
	src/shaders/globe.frag
	src/shaders/leaf.frag
	src/shaders/leaf.vert
	src/shaders/line.frag
	src/shaders/line.vert
	src/shaders/litter.frag
	src/shaders/litter.vert
	src/shaders/map.frag
	src/shaders/map.vert
	src/shaders/road.frag
	src/shaders/road.vert
	src/shaders/over.frag
	src/shaders/star.frag
	src/shaders/star.vert
	src/shaders/tile.vert
	src/shaders/vignette.frag
)

# The traffic cameras' video. The workflow's "FFmpeg" step fills this, -DAPP_VIDEO=<where>: include/libavcodec,
# lib/libavcodec.a and lib/libavutil.a, FFmpeg's H.264 decoder alone (deps/ffmpeg.sh). src/video.c is the app's
# way to it, src/hls.c takes the cameras' streams apart for it, and src/video_port.c has the one call of the C
# library's that FFmpeg wants and xsdk hasn't.
set(APP_VIDEO "" CACHE PATH "Where FFmpeg's H.264 decoder for the console was built")
file(GLOB APP_VIDEO_LIBRARIES "${APP_VIDEO}/lib/*.a")
if(NOT EXISTS "${APP_VIDEO}/include/libavcodec/avcodec.h" OR NOT APP_VIDEO_LIBRARIES)
	message(FATAL_ERROR "APP_VIDEO (\"${APP_VIDEO}\") must hold include/libavcodec/avcodec.h and lib/*.a")
endif()
target_sources(app PRIVATE src/hls.c src/video.c src/video_port.c)
target_include_directories(app SYSTEM PRIVATE "${APP_VIDEO}/include")
target_link_libraries(app PRIVATE ${APP_VIDEO_LIBRARIES})

# A title ID of its own, "WG36", keeps the app apart from other titles on the dashboard.
xsdk_add_xex(app TITLE_ID 0x57473336 NAME "WeatherGuru 360" VERSION 0.5.0.0)
