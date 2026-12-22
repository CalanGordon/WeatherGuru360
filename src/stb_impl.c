// The one place stb's image code is compiled: the decoder for JPEG and PNG (third_party/stb/stb_image.h) and the JPEG
// writer (stb_image_write.h), both public domain. Built without -Wall -Wextra -Werror, as the code isn't this app's
// (CMakeLists.txt).

// Files come from memory and go out through a function, so stb needs no stdio of its own.
#define STBI_NO_STDIO
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
// Its failure reason is then one variable for every thread, which only makes a failed decode's message less sure.
#define STBI_NO_THREAD_LOCALS
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
