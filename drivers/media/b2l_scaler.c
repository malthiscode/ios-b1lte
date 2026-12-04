/* B1L-0432: guacamole sweet_scaler.c (sysctls of B2LM2Scaler.cpp) */
/*
 * b2l_scaler.c: sysctls for the CPU AppleM2ScalerCSCDriver stand-in (iokit/Kernel/arm/B2LM2Scaler.cpp).
 * 2026-11-19 (ios-sweet, Claude): landscape games were black because backboardd's QuartzCore copies its portrait
 * surface into landscape ones through the scaler (IOSurfaceAcceleratorTransformSurface, ~65 a second), which the
 * stand-in refused.
 *
 *   kern.b2l_scaler_rot   (rw) how a request whose destination is the source turned (W x H -> H x W) is done:
 *                           0 refuse (as before), 1 clockwise, 2 counter-clockwise (default 1)
 *   kern.b2l_scaler_last  (r)  the latest refused or rotated request, 0x170 bytes in hex, with its surfaces
 *   kern.b2l_scaler_stats (r)  counters
 */
#if defined(ARM64_BOARD_CONFIG_B2L)
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/sysctl.h>
#include <sys/errno.h>
#include <kern/kalloc.h>

int b2l_scaler_rot = 1;
/* 2026-11-22: rectangle requests (B2LM2Scaler.cpp b2l_scaler_parse_rects, HEIC tile stitching). On by default on
 * macOS, and on iOS in mode 2: the first iOS build with it (mode 1) broke the GUI (garbled screen, no touch): backboardd's own per-frame
 * requests with rectangles were taken as tile copies. Boot-arg b2lscalerrect=0/1/2 or kern.b2l_scaler_rect: 0 off,
 * 1 on, 2 on except for backboardd (its own display copies; wallpaper tile stitching runs in other processes). */
#if XNU_TARGET_OS_OSX
int b2l_scaler_rects = 1;
#else
int b2l_scaler_rects = 2;    /* iOS: wallpaper tiles yes, backboardd's display copies no (tested 2026-11-23: lock screen wallpaper OK) */
#endif
SYSCTL_INT(_kern, OID_AUTO, b2l_scaler_rect, CTLFLAG_RW | CTLFLAG_LOCKED, &b2l_scaler_rects, 0,
    "B2LM2Scaler rectangle requests: 0 refuse (as before), 1 do, 2 do except backboardd's");
/* 2026-11-23: direction of rectangle requests. 1 (default): +000 is the source (16.16 rectangle, size at +048), +004
 * the destination (pixel rectangle, size at +070): decoded HEIC tiles go INTO the whole picture. 0: the other way
 * round (the 2026-11-23 morning builds; macOS login came out solid green = an untouched '444f' picture, iOS home
 * screen black). Boot-arg b2lscalerswap=0 or kern.b2l_scaler_swap=0 goes back to that. */
int b2l_scaler_swap = 1;
SYSCTL_INT(_kern, OID_AUTO, b2l_scaler_swap, CTLFLAG_RW | CTLFLAG_LOCKED, &b2l_scaler_swap, 0,
    "B2LM2Scaler rectangle requests: 1 copy +000 into +004 (tiles into the picture), 0 copy +004 into +000");
/* 2026-11-23: ms to wait before a rectangle copy from a YUV tile. The HEIC decoder is still writing the tile when
 * the copy is asked for (macOS login wallpaper: mosaic at 0, clean from 32 ms). macOS 35 until the real wait (what
 * SecurityAgent's selector 10/4 calls ask for) is done; iOS 0 (PosterBoard is killed by its watchdog when slow). */
#if XNU_TARGET_OS_OSX
int b2l_scaler_wait_ms = 35;
#else
int b2l_scaler_wait_ms = 0;
#endif
SYSCTL_INT(_kern, OID_AUTO, b2l_scaler_wait_ms, CTLFLAG_RW | CTLFLAG_LOCKED, &b2l_scaler_wait_ms, 0,
    "B2LM2Scaler: ms to wait before a rectangle copy from a YUV tile (test)");
uint8_t b2l_scaler_last[0x170];
char b2l_scaler_last_what[160];
uint32_t b2l_scaler_last_n;
uint64_t b2l_scaler_count_copied, b2l_scaler_count_rotated, b2l_scaler_count_refused, b2l_scaler_count_us;

SYSCTL_INT(_kern, OID_AUTO, b2l_scaler_rot, CTLFLAG_RW | CTLFLAG_LOCKED, &b2l_scaler_rot, 0,
    "B2LM2Scaler: turned requests 0 refuse, 1 clockwise, 2 counter-clockwise");

static int
sysctl_b2l_scaler_last(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	const size_t cap = 2048;
	char *s = kalloc_data(cap, Z_WAITOK | Z_ZERO);
	if (s == NULL) {
		return ENOMEM;
	}
	size_t n = (size_t)snprintf(s, cap, "#%u %s", b2l_scaler_last_n, b2l_scaler_last_what);
	for (uint32_t o = 0; o < sizeof(b2l_scaler_last) && n + 16 < cap; o += 4) {
		uint32_t v;
		bcopy(b2l_scaler_last + o, &v, sizeof(v));
		if (o % 32 == 0) {
			n += (size_t)snprintf(s + n, cap - n, "\n+%03x:", o);
		}
		n += (size_t)snprintf(s + n, cap - n, " %08x", v);
	}
	int e = SYSCTL_OUT(req, s, strlen(s) + 1);
	kfree_data(s, cap);
	return e;
}
SYSCTL_PROC(_kern, OID_AUTO, b2l_scaler_last, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_b2l_scaler_last, "A",
    "B2LM2Scaler: the latest refused or rotated request (hex)");

static int
sysctl_b2l_scaler_stats(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	char s[200];
	uint64_t done = b2l_scaler_count_copied + b2l_scaler_count_rotated;
	snprintf(s, sizeof(s), "copied %llu rotated %llu refused %llu | rot %d | avg %llu us per done request",
	    b2l_scaler_count_copied, b2l_scaler_count_rotated, b2l_scaler_count_refused, b2l_scaler_rot,
	    done ? b2l_scaler_count_us / done : 0);
	return SYSCTL_OUT(req, s, strlen(s) + 1);
}
SYSCTL_PROC(_kern, OID_AUTO, b2l_scaler_stats, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_b2l_scaler_stats, "A",
    "B2LM2Scaler: counters");
#endif /* ARM64_BOARD_CONFIG_B2L */
