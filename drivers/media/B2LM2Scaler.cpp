/* B1L-0432: guacamole xnu/patches/0262 + xnu/ios27 scaler-rotate + xnu/macos27/0020-0023 (CPU AppleM2ScalerCSCDriver;
 * HEIC tile stitching for macOS; Language Chooser / login wallpaper). Registered on macOS only (KernelConfigTables). */
/*
 * CPU stand-in for Apple's AppleM2ScalerCSCDriver / IOSurfaceAccelerator.
 *
 * IOSurfaceAccelerator.framework opens the service with type 0 and sends
 * selector 1 via IOConnectCallStructMethod. The ordinary request contains
 * destination/source IOSurface IDs at byte offsets 0 and 4; the request is
 * 0x170 bytes. This fallback intentionally implements the common full-surface
 * copy/scale path. It supports packed 32-bit BGRA/RGBA and 420f/420v input
 * converted to packed output. Unknown options/rect encodings are logged and
 * rejected instead of silently corrupting a surface.
 */
#include <pexpert/arm64/board_config.h>

#if defined(B2L)
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <sys/proc.h>
#include "B2LSurface.h"
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <libkern/libkern.h>

class AppleM2ScalerCSCDriver : public IOService {
    OSDeclareDefaultStructors(AppleM2ScalerCSCDriver);
public:
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(AppleM2ScalerCSCDriver, IOService);

bool
AppleM2ScalerCSCDriver::start(IOService *provider)
{
    if (!IOService::start(provider)) return false;
    setProperty(kIOUserClientClassKey, "AppleM2ScalerCSCDriverUserClient");
    setProperty("IONameMatched", "AppleM2ScalerCSCDriver");
    registerService();
    IOLog("B2L SCALER: AppleM2ScalerCSCDriver registered (CPU fallback)\n");
    return true;
}

class AppleM2ScalerCSCDriverUserClient : public IOUserClient {
    OSDeclareDefaultStructors(AppleM2ScalerCSCDriverUserClient);
public:
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
        IOExternalMethodDispatch *dispatch, OSObject *target,
        void *reference) APPLE_KEXT_OVERRIDE;
    /* 2026-11-22: without these every IOSurfaceAccelerator user leaked its connection (217 open after one boot) and
     * IOSurfaceAcceleratorCreate logged "Failed to set client property" (IOConnectSetCFProperties) for each one. */
    IOReturn clientClose(void) APPLE_KEXT_OVERRIDE { terminate(); return kIOReturnSuccess; }
    IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE { (void)properties; return kIOReturnSuccess; }
};
OSDefineMetaClassAndStructors(AppleM2ScalerCSCDriverUserClient, IOUserClient);

static uint32_t b2l_scaler_log_count;
static inline uint32_t
b2l_scaler_u32(const uint8_t *p)
{
    uint32_t v;
    bcopy(p, &v, sizeof(v));
    return v;
}

static inline bool
b2l_scaler_fourcc(uint32_t f, char a, char b, char c, char d)
{
    return f == (((uint32_t)(uint8_t)a << 24) | ((uint32_t)(uint8_t)b << 16) |
        ((uint32_t)(uint8_t)c << 8) | (uint32_t)(uint8_t)d);
}

static uint8_t
b2l_scaler_clamp(int v)
{
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static bool
b2l_scaler_convert(B2LSurface *src, B2LSurface *dst)
{
    if (src == NULL || dst == NULL || !src->width || !src->height ||
        !dst->width || !dst->height || src->width > 16384 || src->height > 16384 ||
        dst->width > 16384 || dst->height > 16384) return false;
    uintptr_t sb = src->kernelAddress(), db = dst->kernelAddress();
    if (!sb || !db) return false;
    bool srcBGRA = b2l_scaler_fourcc(src->pixelFormat, 'B','G','R','A');
    bool srcRGBA = b2l_scaler_fourcc(src->pixelFormat, 'R','G','B','A');
    bool src420f = b2l_scaler_fourcc(src->pixelFormat, '4','2','0','f');
    bool src420v = b2l_scaler_fourcc(src->pixelFormat, '4','2','0','v');
    bool dstBGRA = b2l_scaler_fourcc(dst->pixelFormat, 'B','G','R','A');
    bool dstRGBA = b2l_scaler_fourcc(dst->pixelFormat, 'R','G','B','A');
    if ((!srcBGRA && !srcRGBA && !src420f && !src420v) || (!dstBGRA && !dstRGBA)) return false;

    uint32_t sw = src->width, sh = src->height, dw = dst->width, dh = dst->height;
    uint32_t sp = src->bytesPerRow, dp = dst->bytesPerRow;
    if (srcBGRA || srcRGBA) {
        if (sp < sw * 4 || dp < dw * 4) return false;
    } else {
        if (src->planeCount < 2 || src->planes[0].bytesPerRow < sw ||
            src->planes[1].bytesPerRow < ((sw + 1) & ~1u)) return false;
    }
    uint8_t *s = (uint8_t *)sb + src->offset;
    uint8_t *d = (uint8_t *)db + dst->offset;
    uint64_t srcEnd, dstEnd;
    uint64_t srcRowBytes = (srcBGRA || srcRGBA) ? (uint64_t)sw * 4 : sw;
    uint64_t dstRowBytes = (uint64_t)dw * 4;
    if (__builtin_mul_overflow((uint64_t)(sh - 1), (uint64_t)sp, &srcEnd) ||
        __builtin_add_overflow(srcEnd, srcRowBytes, &srcEnd) ||
        __builtin_add_overflow(srcEnd, (uint64_t)src->offset, &srcEnd) ||
        srcEnd > src->allocSize ||
        __builtin_mul_overflow((uint64_t)(dh - 1), (uint64_t)dp, &dstEnd) ||
        __builtin_add_overflow(dstEnd, dstRowBytes, &dstEnd) ||
        __builtin_add_overflow(dstEnd, (uint64_t)dst->offset, &dstEnd) ||
        dstEnd > dst->allocSize) return false;
    uint8_t *yplane = NULL, *uvplane = NULL;
    uint32_t yp = 0, uvp = 0;
    if (src420f || src420v) {
        uint64_t yEnd, uvEnd;
        yplane = (uint8_t *)sb + src->planes[0].offset;
        uvplane = (uint8_t *)sb + src->planes[1].offset;
        yp = src->planes[0].bytesPerRow;
        uvp = src->planes[1].bytesPerRow;
        uint64_t chromaRows = ((uint64_t)sh + 1) / 2;
        uint64_t chromaBytes = ((uint64_t)sw + 1) & ~1ull;
        if (__builtin_mul_overflow((uint64_t)(sh - 1), (uint64_t)yp, &yEnd) ||
            __builtin_add_overflow(yEnd, (uint64_t)sw, &yEnd) ||
            __builtin_add_overflow(yEnd, (uint64_t)src->planes[0].offset, &yEnd) ||
            yEnd > src->allocSize ||
            __builtin_mul_overflow(chromaRows - 1, (uint64_t)uvp, &uvEnd) ||
            __builtin_add_overflow(uvEnd, chromaBytes, &uvEnd) ||
            __builtin_add_overflow(uvEnd, (uint64_t)src->planes[1].offset, &uvEnd) ||
            uvEnd > src->allocSize) return false;
    }
    /* Default API operation scales the full source to the full destination.
     * Rectangles are retained in the public 0x58 request but CA's snapshot
     * TransferSurface path supplies no rectangles; TransformSurface rectangle
     * encoding differs by API generation and is logged until field evidence is
     * available. */
    for (uint32_t y = 0; y < dh; y++) {
        uint32_t sy = (uint32_t)((uint64_t)y * sh / dh);
        for (uint32_t x = 0; x < dw; x++) {
            uint32_t sx = (uint32_t)((uint64_t)x * sw / dw);
            uint8_t r, g, b, a = 255;
            if (srcBGRA || srcRGBA) {
                const uint8_t *p = s + (uint64_t)sy * sp + (uint64_t)sx * 4;
                if (srcBGRA) { b=p[0]; g=p[1]; r=p[2]; a=p[3]; }
                else { r=p[0]; g=p[1]; b=p[2]; a=p[3]; }
            } else {
                int yy = yplane[(uint64_t)sy * yp + sx];
                const uint8_t *uv = uvplane + (uint64_t)(sy / 2) * uvp + (sx & ~1u);
                int u = uv[0], v = uv[1];
                int c = src420v ? yy - 16 : yy;
                int d1 = u - 128, e1 = v - 128;
                /* BT.601: 420v is video range; 420f is full range. */
                if (src420v) {
                    r = b2l_scaler_clamp((298*c + 409*e1 + 128) >> 8);
                    g = b2l_scaler_clamp((298*c - 100*d1 - 208*e1 + 128) >> 8);
                    b = b2l_scaler_clamp((298*c + 516*d1 + 128) >> 8);
                } else {
                    r = b2l_scaler_clamp(yy + ((359 * e1 + 128) >> 8));
                    g = b2l_scaler_clamp(yy - ((88 * d1 + 183 * e1 + 128) >> 8));
                    b = b2l_scaler_clamp(yy + ((454 * d1 + 128) >> 8));
                }
            }
            uint8_t *q = d + (uint64_t)y * dp + (uint64_t)x * 4;
            if (dstBGRA) { q[0]=b; q[1]=g; q[2]=r; q[3]=a; }
            else { q[0]=r; q[1]=g; q[2]=b; q[3]=a; }
        }
    }
    return true;
}

/* 2026-11-19: a request whose destination is the source turned (W x H into H x W, both 32-bit RGB): QuartzCore's
 * copy_iosurface in landscape (backboardd, 828x1792 -> 1792x828 about 65 times a second). Its rectangles are not
 * decoded yet (they are nonzero); the whole surface is turned. Direction from kern.b2l_scaler_rot (bsd/dev/
 * b2l_scaler.c): 1 clockwise (the source's top row becomes the right column), 2 counter-clockwise. Done in 32x32
 * tiles so the column-wise reads stay in cache. */
extern "C" {
extern int b2l_scaler_rot;
extern int b2l_scaler_rects;
extern int b2l_scaler_swap;
extern int b2l_scaler_wait_ms;
extern uint8_t b2l_scaler_last[0x170];
extern char b2l_scaler_last_what[160];
extern uint32_t b2l_scaler_last_n;
extern uint64_t b2l_scaler_count_copied, b2l_scaler_count_rotated, b2l_scaler_count_refused, b2l_scaler_count_us;
}

static bool
b2l_scaler_is32(B2LSurface *s)
{
    return s && (b2l_scaler_fourcc(s->pixelFormat, 'B','G','R','A') || b2l_scaler_fourcc(s->pixelFormat, 'R','G','B','A'));
}

static bool
b2l_scaler_turned(B2LSurface *src, B2LSurface *dst)
{
    return b2l_scaler_is32(src) && b2l_scaler_is32(dst) && src->width && src->height &&
        src->width != src->height && src->width == dst->height && src->height == dst->width;
}

static bool
b2l_scaler_rotate(B2LSurface *src, B2LSurface *dst, int dir)
{
    if (dir != 1 && dir != 2) return false;
    uintptr_t sb = src->kernelAddress(), db = dst->kernelAddress();
    if (!sb || !db) return false;
    uint32_t sw = src->width, sh = src->height, dw = dst->width, dh = dst->height;
    uint32_t sp = src->bytesPerRow, dp = dst->bytesPerRow;
    if (sw > 16384 || sh > 16384 || sp < sw * 4 || dp < dw * 4) return false;
    uint64_t srcEnd = (uint64_t)(sh - 1) * sp + (uint64_t)sw * 4 + src->offset;
    uint64_t dstEnd = (uint64_t)(dh - 1) * dp + (uint64_t)dw * 4 + dst->offset;
    if (srcEnd > src->allocSize || dstEnd > dst->allocSize) return false;
    const uint8_t *s = (const uint8_t *)sb + src->offset;
    uint8_t *d = (uint8_t *)db + dst->offset;
    bool swapRB = src->pixelFormat != dst->pixelFormat;
    for (uint32_t ty = 0; ty < dh; ty += 32) {
        for (uint32_t tx = 0; tx < dw; tx += 32) {
            uint32_t ey = ty + 32 < dh ? ty + 32 : dh, ex = tx + 32 < dw ? tx + 32 : dw;
            for (uint32_t y = ty; y < ey; y++) {
                uint32_t *q = (uint32_t *)(d + (uint64_t)y * dp);
                for (uint32_t x = tx; x < ex; x++) {
                    /* clockwise: dst(x,y) = src(y, dw-1-x); counter-clockwise: dst(x,y) = src(dh-1-y, x) */
                    uint32_t sx = dir == 1 ? y : dh - 1 - y;
                    uint32_t sy = dir == 1 ? dw - 1 - x : x;
                    uint32_t v = *(const uint32_t *)(s + (uint64_t)sy * sp + (uint64_t)sx * 4);
                    if (swapRB) v = (v & 0xff00ff00u) | ((v >> 16) & 0xffu) | ((v & 0xffu) << 16);
                    q[x] = v;
                }
            }
        }
    }
    return true;
}

static void
b2l_scaler_note(const uint8_t *in, const char *what, B2LSurface *src, B2LSurface *dst, uint32_t srcID, uint32_t dstID)
{
    bcopy(in, b2l_scaler_last, sizeof(b2l_scaler_last));
    b2l_scaler_last_n++;
    snprintf(b2l_scaler_last_what, sizeof(b2l_scaler_last_what), "%s src=%u %08x %ux%u rows %u dst=%u %08x %ux%u rows %u", what,
        srcID, src ? src->pixelFormat : 0, src ? src->width : 0, src ? src->height : 0, src ? src->bytesPerRow : 0,
        dstID, dst ? dst->pixelFormat : 0, dst ? dst->width : 0, dst ? dst->height : 0, dst ? dst->bytesPerRow : 0);
}

/* 2026-11-22: rectangle requests (sub-rectangle of the source into a sub-rectangle of the destination). ImageIO
 * stitches HEIC grid tiles with these: each 512x512 tile (clipped at the right/bottom edge) goes to its place in the
 * whole picture. They were all refused, which left the wallpapers (iOS and macOS) with missing and stale squares.
 * Request layout, from a refused request (Sonoma Horizon, the bottom-right tile):
 *   +000 u32 source surface ID          +004 u32 destination surface ID
 *   +028 u64 source x   +030 u64 source y   +038 u64 source width   +040 u64 source height   (16.16 fixed point)
 *   +048 u32 source surface width       +04c u32 source surface height
 *   +060 u32 dest x  +064 dest y  +068 dest width  +06c dest height  (pixels)
 *   +070 u32 destination surface width  +074 u32 destination surface height
 * Taken only when both surfaces' sizes match +048/+070 (which also tells the IDs' order), so the full-surface and the
 * turned (copy_iosurface) paths below are unchanged. Scaling is nearest-neighbour, formats as b2l_scaler_convert. */
struct b2l_scaler_rect { uint32_t x, y, w, h; };

static inline uint64_t
b2l_scaler_u64(const uint8_t *p)
{
    uint64_t v;
    bcopy(p, &v, sizeof(v));
    return v;
}

static bool
b2l_scaler_parse_rects(const uint8_t *in, B2LSurface *dst, B2LSurface *src, b2l_scaler_rect *sr, b2l_scaler_rect *dr)
{
    /* 2026-11-23: +000 is the DESTINATION (as the rest of this file has it; the turned copy depends on it), with its
     * size at +048 and its rectangle at +028..+040 (16.16); the source is +004, size at +070, rectangle at +060..+06c
     * (pixels). Read the other way round (first version), the copies went from the empty tiles into the decoded
     * picture: wallpapers came out black. Example: dst 56x56 thumbnail <- src 128x64 whole (0,0 128x64).
     * Later the same day (macOS login solid green, iOS home screen black) the order of the logged copies showed the
     * first reading was right after all: the black then came from '420f' sources being refused part-way. Which way the
     * copy goes is now kern.b2l_scaler_swap (externalMethod); the names here stay +000 "dst", +004 "src". */
    uint32_t dW = b2l_scaler_u32(in + 0x48), dH = b2l_scaler_u32(in + 0x4c);
    uint32_t sW = b2l_scaler_u32(in + 0x70), sH = b2l_scaler_u32(in + 0x74);
    if (!dst || !src || !dW || !dH || !sW || !sH || dst->width != dW || dst->height != dH ||
        src->width != sW || src->height != sH) return false;
    uint64_t dx = b2l_scaler_u64(in + 0x28) >> 16, dy = b2l_scaler_u64(in + 0x30) >> 16;
    uint64_t dw = b2l_scaler_u64(in + 0x38) >> 16, dh = b2l_scaler_u64(in + 0x40) >> 16;
    uint32_t sx = b2l_scaler_u32(in + 0x60), sy = b2l_scaler_u32(in + 0x64);
    uint32_t sw = b2l_scaler_u32(in + 0x68), sh = b2l_scaler_u32(in + 0x6c);
    /* a zero rectangle means the whole surface */
    if (!dw && !dh && !dx && !dy) { dw = dW; dh = dH; }
    if (!sw && !sh && !sx && !sy) { sw = sW; sh = sH; }
    if (!sw || !sh || !dw || !dh || (uint64_t)sx + sw > sW || (uint64_t)sy + sh > sH ||
        dx + dw > dW || dy + dh > dH) return false;
    *sr = (b2l_scaler_rect){ sx, sy, sw, sh };
    *dr = (b2l_scaler_rect){ (uint32_t)dx, (uint32_t)dy, (uint32_t)dw, (uint32_t)dh };
    return true;
}

/*
 * 2026-11-23: one YUV biplanar surface's planes, bounds-checked against the surface's allocation. sub: chroma
 * subsampling, 2 for '420f'/'420v' (one CbCr pair per 2x2 pixels), 1 for '444f'/'444v' (a pair per pixel; macOS's
 * login and desktop wallpapers and iOS's iPhone 14 Pro wallpapers come as '444f'). video: '...v' (16-235/240).
 */
struct b2l_scaler_yuv { uint8_t *y, *uv; uint32_t yp, uvp, sub; bool video; };

static bool
b2l_scaler_yuv_kind(uint32_t f, uint32_t *sub, bool *video)
{
    if (b2l_scaler_fourcc(f, '4','2','0','f')) { *sub = 2; *video = false; return true; }
    if (b2l_scaler_fourcc(f, '4','2','0','v')) { *sub = 2; *video = true; return true; }
    if (b2l_scaler_fourcc(f, '4','4','4','f')) { *sub = 1; *video = false; return true; }
    if (b2l_scaler_fourcc(f, '4','4','4','v')) { *sub = 1; *video = true; return true; }
    return false;
}

static bool
b2l_scaler_yuv_planes(B2LSurface *s, uintptr_t base, b2l_scaler_yuv *o)
{
    uint32_t w = s->width, h = s->height;
    if (!b2l_scaler_yuv_kind(s->pixelFormat, &o->sub, &o->video) || s->planeCount < 2) return false;
    uint64_t cw = ((uint64_t)w + o->sub - 1) / o->sub, ch = ((uint64_t)h + o->sub - 1) / o->sub;
    o->yp = s->planes[0].bytesPerRow;
    o->uvp = s->planes[1].bytesPerRow;
    if (o->yp < w || o->uvp < cw * 2) return false;
    if ((uint64_t)(h - 1) * o->yp + w + s->planes[0].offset > s->allocSize ||
        (ch - 1) * o->uvp + cw * 2 + s->planes[1].offset > s->allocSize) return false;
    o->y = (uint8_t *)base + s->planes[0].offset;
    o->uv = (uint8_t *)base + s->planes[1].offset;
    return true;
}

/*
 * A rectangle of the source into a rectangle of the destination, nearest neighbour.
 * Source: BGRA, RGBA, 420f, 420v, 444f, 444v. Destination: BGRA, RGBA, and (2026-11-23) the same YUV formats: PosterBoard's wallpaper tiles
 * are cut from the BGRA picture into '420f' tile surfaces; refusing those after other tiles had been done left the
 * wallpaper black. YUV <-> RGB as the full-surface path: BT.601, '420f' full range, '420v' video range. YUV -> YUV is
 * copied as it is (luma per pixel, chroma per 2x2 block).
 */
static bool
b2l_scaler_convert_rect(B2LSurface *src, B2LSurface *dst, const b2l_scaler_rect &sr, const b2l_scaler_rect &dr)
{
    if (src == NULL || dst == NULL || src->width > 16384 || src->height > 16384 ||
        dst->width > 16384 || dst->height > 16384) return false;
    uintptr_t sb = src->kernelAddress(), db = dst->kernelAddress();
    if (!sb || !db) return false;
    bool srcBGRA = b2l_scaler_fourcc(src->pixelFormat, 'B','G','R','A');
    bool srcRGBA = b2l_scaler_fourcc(src->pixelFormat, 'R','G','B','A');
    bool dstBGRA = b2l_scaler_fourcc(dst->pixelFormat, 'B','G','R','A');
    bool dstRGBA = b2l_scaler_fourcc(dst->pixelFormat, 'R','G','B','A');
    uint32_t ssub, dsub;
    bool svid, dvid;
    bool srcYUV = b2l_scaler_yuv_kind(src->pixelFormat, &ssub, &svid);
    bool dstYUV = b2l_scaler_yuv_kind(dst->pixelFormat, &dsub, &dvid);
    if ((!srcBGRA && !srcRGBA && !srcYUV) || (!dstBGRA && !dstRGBA && !dstYUV)) return false;
    uint32_t sW = src->width, sH = src->height, dW = dst->width, dH = dst->height;
    uint32_t sp = src->bytesPerRow, dp = dst->bytesPerRow;
    const uint8_t *s = NULL;
    uint8_t *d = NULL;
    b2l_scaler_yuv sy4 = {}, dy4 = {};
    if (srcYUV) {
        if (!b2l_scaler_yuv_planes(src, sb, &sy4)) return false;
    } else {
        if (sp < sW * 4 || (uint64_t)(sH - 1) * sp + (uint64_t)sW * 4 + src->offset > src->allocSize) return false;
        s = (const uint8_t *)sb + src->offset;
    }
    if (dstYUV) {
        if (!b2l_scaler_yuv_planes(dst, db, &dy4)) return false;
    } else {
        if (dp < dW * 4 || (uint64_t)(dH - 1) * dp + (uint64_t)dW * 4 + dst->offset > dst->allocSize) return false;
        d = (uint8_t *)db + dst->offset;
    }
    bool same32 = (srcBGRA && dstBGRA) || (srcRGBA && dstRGBA);
    for (uint32_t y = 0; y < dr.h; y++) {
        uint32_t syy = sr.y + (uint32_t)((uint64_t)y * sr.h / dr.h);
        uint32_t py = dr.y + y;
        if (same32 && sr.w == dr.w) {
            bcopy(s + (uint64_t)syy * sp + (uint64_t)sr.x * 4, d + (uint64_t)py * dp + (uint64_t)dr.x * 4, (size_t)dr.w * 4);
            continue;
        }
        for (uint32_t x = 0; x < dr.w; x++) {
            uint32_t sx = sr.x + (uint32_t)((uint64_t)x * sr.w / dr.w);
            uint32_t px = dr.x + x;
            if (srcYUV && dstYUV && sy4.video == dy4.video) {
                dy4.y[(uint64_t)py * dy4.yp + px] = sy4.y[(uint64_t)syy * sy4.yp + sx];
                if (px % dy4.sub == 0 && py % dy4.sub == 0) {
                    const uint8_t *suv = sy4.uv + (uint64_t)(syy / sy4.sub) * sy4.uvp + (uint64_t)(sx / sy4.sub) * 2;
                    uint8_t *duv = dy4.uv + (uint64_t)(py / dy4.sub) * dy4.uvp + (uint64_t)(px / dy4.sub) * 2;
                    duv[0] = suv[0];
                    duv[1] = suv[1];
                }
                continue;
            }
            int r, g, b, a = 255;
            if (!srcYUV) {
                const uint8_t *q = s + (uint64_t)syy * sp + (uint64_t)sx * 4;
                if (srcBGRA) { b = q[0]; g = q[1]; r = q[2]; a = q[3]; }
                else { r = q[0]; g = q[1]; b = q[2]; a = q[3]; }
            } else {
                int yy = sy4.y[(uint64_t)syy * sy4.yp + sx];
                const uint8_t *uv = sy4.uv + (uint64_t)(syy / sy4.sub) * sy4.uvp + (uint64_t)(sx / sy4.sub) * 2;
                int d1 = uv[0] - 128, e1 = uv[1] - 128;
                if (sy4.video) {
                    int c = yy - 16;
                    r = b2l_scaler_clamp((298 * c + 409 * e1 + 128) >> 8);
                    g = b2l_scaler_clamp((298 * c - 100 * d1 - 208 * e1 + 128) >> 8);
                    b = b2l_scaler_clamp((298 * c + 516 * d1 + 128) >> 8);
                } else {
                    r = b2l_scaler_clamp(yy + ((359 * e1 + 128) >> 8));
                    g = b2l_scaler_clamp(yy - ((88 * d1 + 183 * e1 + 128) >> 8));
                    b = b2l_scaler_clamp(yy + ((454 * d1 + 128) >> 8));
                }
            }
            if (dstYUV) {
                /* BT.601 full range: Y = .299R + .587G + .114B, Cb/Cr centred on 128; '420v' squeezed to 16-235/240 */
                int Y = (77 * r + 150 * g + 29 * b + 128) >> 8;
                if (dy4.video) Y = 16 + ((Y * 219 + 127) / 255);
                dy4.y[(uint64_t)py * dy4.yp + px] = (uint8_t)b2l_scaler_clamp(Y);
                if (px % dy4.sub == 0 && py % dy4.sub == 0) {
                    int cb = ((-43 * r - 85 * g + 128 * b + 128) >> 8);
                    int cr = ((128 * r - 107 * g - 21 * b + 128) >> 8);
                    if (dy4.video) { cb = cb * 224 / 255; cr = cr * 224 / 255; }
                    uint8_t *duv = dy4.uv + (uint64_t)(py / dy4.sub) * dy4.uvp + (uint64_t)(px / dy4.sub) * 2;
                    duv[0] = (uint8_t)b2l_scaler_clamp(cb + 128);
                    duv[1] = (uint8_t)b2l_scaler_clamp(cr + 128);
                }
            } else {
                uint8_t *q = d + (uint64_t)py * dp + (uint64_t)px * 4;
                if (dstBGRA) { q[0] = (uint8_t)b; q[1] = (uint8_t)g; q[2] = (uint8_t)r; q[3] = (uint8_t)a; }
                else { q[0] = (uint8_t)r; q[1] = (uint8_t)g; q[2] = (uint8_t)b; q[3] = (uint8_t)a; }
            }
        }
    }
    return true;
}

IOReturn
AppleM2ScalerCSCDriverUserClient::externalMethod(uint32_t selector,
    IOExternalMethodArguments *args, __unused IOExternalMethodDispatch *dispatch,
    __unused OSObject *target, __unused void *reference)
{
    /* B1L-0457: selectors 10 (24 bytes: 2, 50000, 500000) and 4 (32 bytes) come before each copy from Language Chooser's
     * CMPhotoScaleAndRotateSession; refused, every session ended in -16990 and the welcome pictures were never made.
     * shortcut: taken as settings a CPU copy has no use for; decode them if a copy comes out wrong. */
    if ((selector == 10 && args != NULL && args->structureInputSize == 24) ||
        (selector == 4 && args != NULL && args->structureInputSize == 32)) {
        static uint32_t ok_said;
        if (++ok_said <= 4) {
            char name[32]; proc_selfname(name, sizeof(name));
            IOLog("B2L SCALER: %s selector=%u accepted as a no-op (B1L-0457)\n", name, selector);
        }
        return kIOReturnSuccess;
    }
    if (selector != 1 || args == NULL || args->structureInput == NULL ||
        args->structureInputSize < 0x170) {
        static uint32_t bad;
        if (++bad <= 16) {
            /* 2026-11-23: SecurityAgent sends selector 10 (24 bytes) and 4 (32 bytes) before every HEIC tile copy;
             * the bytes are logged to find out what they ask for (a wait for the decoder's write?) */
            char name[32]; proc_selfname(name, sizeof(name));
            char hex[3 * 48 + 1] = "";
            uint32_t n = 0;
            if (args && args->structureInput) {
                n = (uint32_t)args->structureInputSize;
                if (n > 48) n = 48;
                for (uint32_t i = 0; i < n; i++)
                    snprintf(hex + i * 3, 4, "%02x ", ((const uint8_t *)args->structureInput)[i]);
            }
            IOLog("B2L SCALER BAD #%u: %s selector=%u in=%u out=%u scalars=%u [%llx %llx] %s\n", bad, name, selector,
                args ? (uint32_t)args->structureInputSize : 0, args ? (uint32_t)args->structureOutputSize : 0,
                args ? args->scalarInputCount : 0, args && args->scalarInputCount > 0 ? args->scalarInput[0] : 0ull,
                args && args->scalarInputCount > 1 ? args->scalarInput[1] : 0ull, hex);
        }
        return kIOReturnBadArgument;
    }
    const uint8_t *in = (const uint8_t *)args->structureInput;
    uint32_t dstID = b2l_scaler_u32(in + 0);
    uint32_t srcID = b2l_scaler_u32(in + 4);
    /* Rect fields are not fully decoded yet. TransferSurface's wrapper passes
     * null rectangles (all zero) at internal offsets 0x28 and 0x58; reject any
     * nonzero rect payload rather than silently ignoring a crop request. */
    bool fullSurface = true;
    for (uint32_t i = 0x28; i < 0x48; i++)
        if (in[i] != 0) fullSurface = false;
    for (uint32_t i = 0x58; i < 0x78; i++)
        if (in[i] != 0) fullSurface = false;
    B2LSurface *src = b2l_surface_copy(srcID);
    B2LSurface *dst = b2l_surface_copy(dstID);
    uint64_t began = mach_absolute_time();
    bool rotated = false, rect = false;
    bool ok = false;
    b2l_scaler_rect sr, dr;
    /* rectangle request (see b2l_scaler_parse_rects): dst is in+0, src in+4, as everywhere in this file */
    static int rect_arg = -1;
    if (rect_arg < 0) {
        uint32_t v = 0;
        rect_arg = PE_parse_boot_argn("b2lscalerrect", &v, sizeof(v)) ? (int)(v > 2 ? 2 : v) : 3;
        if (rect_arg != 3) b2l_scaler_rects = rect_arg;
    }
    static int swap_arg = -1;
    if (swap_arg < 0) {
        uint32_t v = 0;
        swap_arg = PE_parse_boot_argn("b2lscalerswap", &v, sizeof(v)) ? (v ? 1 : 0) : 2;
        if (swap_arg != 2) b2l_scaler_swap = swap_arg;
    }
    /* kern.b2l_scaler_rect: 0 refuse rectangle requests (as before), 1 do them, 2 do them except backboardd's
     * (its own per-frame display copies; the wallpapers' tile stitching runs in other processes) */
    char caller[32];
    proc_selfname(caller, sizeof(caller));
    bool rect_ok = b2l_scaler_rects == 1 || (b2l_scaler_rects == 2 && strcmp(caller, "backboardd") != 0);
    if (rect_ok && !b2l_scaler_turned(src, dst) && b2l_scaler_parse_rects(in, dst, src, &sr, &dr)) {
        rect = true;
        /* parse_rects names +000 "dst" and +004 "src"; with kern.b2l_scaler_swap=1 (default) the copy actually goes
         * from +000 into +004 (see bsd/dev/b2l_scaler.c): the decoded tile into its place in the whole picture */
        bool swap = b2l_scaler_swap != 0;
        B2LSurface *from = swap ? dst : src, *to = swap ? src : dst;
        const b2l_scaler_rect &fr = swap ? dr : sr, &tr = swap ? sr : dr;
        /* kern.b2l_scaler_wait_ms (test, default 0): wait before copying from a YUV tile, in case the decoder is
         * still writing it (the macOS login wallpaper came out as a mosaic of misplaced and black tiles) */
        if (b2l_scaler_wait_ms > 0 && from && !b2l_scaler_is32(from))
            IOSleep((unsigned)(b2l_scaler_wait_ms > 1000 ? 1000 : b2l_scaler_wait_ms));
        ok = b2l_scaler_convert_rect(from, to, fr, tr);
        static uint32_t rectlog;
        if (rectlog++ < 8) {
            IOLog("B2L SCALER RECT%s: %s flags %08x from=%u %08x (%u,%u %ux%u) -> to=%u %08x (%u,%u %ux%u) -> %s\n",
                swap ? "" : " (unswapped)", caller, b2l_scaler_u32(in + 0x20), swap ? dstID : srcID,
                from ? from->pixelFormat : 0, fr.x, fr.y, fr.w, fr.h, swap ? srcID : dstID,
                to ? to->pixelFormat : 0, tr.x, tr.y, tr.w, tr.h, ok ? "copied" : "refused");
        }
    }
    if (!rect)
        ok = fullSurface && b2l_scaler_convert(src, dst);
    if (!ok && !rect && src && dst && b2l_scaler_turned(src, dst) && b2l_scaler_rot) {
        rotated = ok = b2l_scaler_rotate(src, dst, b2l_scaler_rot);
    }
    if (ok) {
        uint64_t ns;
        absolutetime_to_nanoseconds(mach_absolute_time() - began, &ns);
        b2l_scaler_count_us += ns / 1000;
        if (rotated) b2l_scaler_count_rotated++; else b2l_scaler_count_copied++;
    } else {
        b2l_scaler_count_refused++;
    }
    if (!ok || rotated) b2l_scaler_note(in, ok ? "rotated" : "refused", src, dst, srcID, dstID);
    if (b2l_scaler_log_count++ < 32) {
        char name[32]; proc_selfname(name, sizeof(name));
        IOLog("B2L SCALER: %s selector=%u src=%u dst=%u size=%u srcfmt=%08x %ux%u dstfmt=%08x %ux%u srcrect=%08x,%08x,%08x,%08x dstrect=%08x,%08x,%08x,%08x -> %s\n",
            name, selector, srcID, dstID, (uint32_t)args->structureInputSize,
            src ? src->pixelFormat : 0, src ? src->width : 0, src ? src->height : 0,
            dst ? dst->pixelFormat : 0, dst ? dst->width : 0, dst ? dst->height : 0,
            b2l_scaler_u32(in+0x28), b2l_scaler_u32(in+0x2c),
            b2l_scaler_u32(in+0x30), b2l_scaler_u32(in+0x34),
            b2l_scaler_u32(in+0x58), b2l_scaler_u32(in+0x5c),
            b2l_scaler_u32(in+0x60), b2l_scaler_u32(in+0x64),
            rotated ? "rotated" : ok ? "copied" : "unsupported");
    }
    /* 2026-11-19: landscape games are black: QuartzCore's copy_iosurface sends IOSurfaceAcceleratorTransformSurface
     * requests (rectangles set) every frame and gets kIOReturnUnsupported; the 32-line log above is spent by then.
     * Every refused request is counted, and the first 6 (then every 1000th) are logged with the whole 0x170-byte
     * request in hex, to decode the rectangle and rotation fields. */
    if (!ok) {
        static uint32_t refused;
        uint32_t n = ++refused;
        if (n <= 6 || n % 1000 == 0) {
            char name[32]; proc_selfname(name, sizeof(name));
            IOLog("B2L SCALER REFUSED #%u: %s src=%u %08x %ux%u rows %u dst=%u %08x %ux%u rows %u full=%d size=%u\n",
                n, name, srcID, src ? src->pixelFormat : 0, src ? src->width : 0, src ? src->height : 0,
                src ? src->bytesPerRow : 0, dstID, dst ? dst->pixelFormat : 0, dst ? dst->width : 0,
                dst ? dst->height : 0, dst ? dst->bytesPerRow : 0, fullSurface, (uint32_t)args->structureInputSize);
            if (n <= 6) {
                for (uint32_t o = 0; o < 0x170; o += 32) {
                    IOLog("B2L SCALER REFUSED #%u +%03x: %08x %08x %08x %08x %08x %08x %08x %08x\n", n, o,
                        b2l_scaler_u32(in+o), b2l_scaler_u32(in+o+4), b2l_scaler_u32(in+o+8), b2l_scaler_u32(in+o+12),
                        b2l_scaler_u32(in+o+16), b2l_scaler_u32(in+o+20), b2l_scaler_u32(in+o+24), b2l_scaler_u32(in+o+28));
                }
            }
        }
    }
    if (args->structureOutput != NULL && args->structureOutputSize)
        bzero(args->structureOutput, args->structureOutputSize);
    OSSafeReleaseNULL(src);
    OSSafeReleaseNULL(dst);
    return ok ? kIOReturnSuccess : kIOReturnUnsupported;
}
#endif /* B2L */
