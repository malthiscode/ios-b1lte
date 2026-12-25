/*
 * A surface the Galaxy S10's video decoder writes into (drivers/board/s10_mfc.c): held, its two planes as the kernel sees
 * them, and said to be new once they are. Only surfaces of the kernel's own memory: not one made around a program's.
 */
#include <libkern/OSAtomic.h>

#include "MiniIOSurface.h"

struct mfc_planes {                                     /* (as s10_mfc.c has it) */
	uint8_t *y, *uv;
	uint32_t y_stride, uv_stride, y_bytes, uv_bytes;
};

extern "C" void *
hakios_mfc_surface_hold(uint32_t sid, struct mfc_planes *p)
{
	MiniIOSurface *s = MiniIOSurfaceCopy(sid);

	if (s == NULL) {
		return NULL;
	}
	if (s->client != NULL || s->kpixels == NULL || s->info.planeCount != 2 || !s->holds(s->planes[0].offset, s->planes[0].size) ||
	    !s->holds(s->planes[1].offset, s->planes[1].size)) {
		MiniIOSurfaceDrop(s);
		return NULL;
	}
	p->y = s->pixels() + s->planes[0].offset;
	p->uv = s->pixels() + s->planes[1].offset;
	p->y_stride = s->planes[0].bytesPerRow;
	p->uv_stride = s->planes[1].bytesPerRow;
	/* the room each has: a plane's own size may leave out the rows below the picture, which the decoder writes too */
	p->y_bytes = s->planes[1].offset - s->planes[0].offset;
	p->uv_bytes = s->info.allocSize - s->planes[1].offset;
	return s;
}

extern "C" void
hakios_mfc_surface_written(void *surface)
{
	OSIncrementAtomic((volatile SInt32 *)&((MiniIOSurface *)surface)->shared()->seed);
}

extern "C" void
hakios_mfc_surface_drop(void *surface)
{
	MiniIOSurfaceDrop((MiniIOSurface *)surface);
}
