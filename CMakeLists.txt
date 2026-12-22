# An Xbox 360 app built with xSDK. It is only ever built by .github/workflows/build.yml, on GitHub's runners:
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake -DXSDK_TOOLCHAIN=<prefix> \
#     -DCMAKE_BUILD_TYPE=RelWithDebInfo
#   cmake --build build
# That makes build/app.xex, which the workflow publishes as default.xex. Keep it to one xsdk_add_xex target: the
# workflow expects exactly one .xex in build/.
cmake_minimum_required(VERSION 3.25)
project(app C)

add_executable(app
	src/main.c
)
set_target_properties(app PROPERTIES C_STANDARD 17 C_EXTENSIONS ON)
target_compile_options(app PRIVATE -Wall -Wextra -Werror)

# GLSL and HLSL shaders go through xsdk_add_shaders(app a.vert a.frag), which writes app_shaders.h. HLSL needs
# glslang-xenon, which the toolchain release doesn't hold yet (CLAUDE.md, "Not in the toolchain release").
#
# An app that keeps saves, or should show a name of its own on the dashboard, takes a title ID and a name:
#   xsdk_add_xex(app TITLE_ID 0x12345678 NAME "My app" VERSION 1.0.0.0)
# Without them it shares xsdk's default title ID, 0x5853444B, with every other title that has none.
xsdk_add_xex(app)
