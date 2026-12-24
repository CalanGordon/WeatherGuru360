// Draws the cameras (src/cams.h): their marks on the globe, and holds the picture of the one watched as a
// texture, twice over, written to the one no queued frame reads.
#ifndef APP_CAMS_DRAW_H
#define APP_CAMS_DRAW_H

#include <stdbool.h>
#include <stdint.h>

#include "camera.h"
#include "cams.h"
#include "xsdk/gpu.h"
#include "xsdk/texture.h"

typedef struct {
	XsdkShader vertex;
	XsdkShader pixel;
	XsdkBlendState blend;
	XsdkDepthStencilState depth_off;
	volatile uint32_t *memory;
	uint32_t indices_address;
	uint32_t vertices_address;
	bool ready;
	// How many of the table's cameras have their corners on the GPU, and which sphere those are on.
	uint32_t written;
	// Of those, the ones of stills, whose marks are the vertices' first, and the ones that stream video, whose
	// marks are their last, backwards: each kind is drawn in its own colour.
	uint32_t stills;
	uint32_t videos;
	bool squashed;
	// The picture's two textures, which of them the frame reads, the picture's size, 0 by 0 for none, and the
	// loader's number of it.
	XsdkTexture pictures[2];
	bool pictures_ready;
	uint32_t shown;
	uint32_t width;
	uint32_t height;
	uint32_t serial;
	// For the log: frames the marks were drawn in, and pictures written.
	uint32_t frames;
	uint32_t pictures_written;
} CamsDraw;

void cams_draw_create(CamsDraw *draw);
void cams_draw_destroy(CamsDraw *draw);
// Once a frame, before anything is drawn: writes the marks of cameras that have arrived, some a frame, all of
// them again when the sphere drawn changes, and takes a new picture if the loader has one.
void cams_draw_update(CamsDraw *draw, bool squashed);
// The marks, each times `shown`, 0 to 1.
void cams_draw_marks(CamsDraw *draw, const Camera *camera, float width, float height, float shown);
// The picture's texture and its size, or NULL while there is none.
const XsdkTexture *cams_draw_picture(const CamsDraw *draw, uint32_t *width, uint32_t *height);

#endif
