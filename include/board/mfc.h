/*
 * /dev/hakios-mfc: the Galaxy S10's video decoder and H.264 encoder (Exynos 9820, MFC v13) for user space: drivers/board/s10_mfc.c, boot-arg
 * s10_mfc=2. One client at a time: open(), HAKIOS_MFC_OPEN with the stream's parameter sets, then HAKIOS_MFC_DECODE with
 * one access unit at a time (Annex B) and either an IOSurface for the picture to be decoded into (HAKIOS_MFC_ZERO_COPY)
 * or the planes a shown picture is copied to; bytes = 0 drains. HAKIOS_MFC_OPEN again starts over (needed after a drain).
 *
 * A picture is shown by the call that decoded it, in the stream's order; the client puts them in order.
 *
 * ENOTSUP (HEVC without s10_mfc=3), EBUSY, EIO: use software. ESTALE: the stream changed size, open again. EBADMSG: this unit is broken, the next may not be.
 *
 * Or, instead of the decoder: HAKIOS_MFC_ENCODE_OPEN, then HAKIOS_MFC_ENCODE with one NV12 picture at a time; its unit is
 * there when the call returns (Annex B, no B pictures). Opening either ends the other. The two encoder structures are
 * danstronics/ios27-s9plus-exynos's (bsd/dev/hakios.mfc_enc_dev.h, the Galaxy S9+'s, APSL-2.0).
 *
 * From Scion-Project/hackios-xnu-kernel, xnu/files/bsd/sys/hakios.mfc.h (the Galaxy S9's), APSL-2.0. The same structures.
 */
#ifndef _SYS_HAKIOS_MFC_H_
#define _SYS_HAKIOS_MFC_H_

#include <stdint.h>
#include <sys/ioccom.h>

#define HAKIOS_MFC_H264         0
#define HAKIOS_MFC_HEVC         1
#define HAKIOS_MFC_ZERO_COPY    1u

struct hakios_mfc_open {
	uint32_t codec;                 /* in */
	uint32_t header_bytes;          /* in: Annex B with the parameter sets */
	uint64_t header;                /* in */
	uint32_t width, height;         /* out: the shown size */
	uint32_t flags;                 /* in: HAKIOS_MFC_ZERO_COPY to ask; out: whether pictures go into the client's surfaces */
	uint32_t stride;                /* out, zero copy: the bytes a row a surface must have, both planes */
	uint32_t rows;                  /* out, zero copy: the rows of luma it must have, unseen ones included; half of them of chroma */
	uint32_t reserved;
};

struct hakios_mfc_decode {
	uint64_t stream;                /* in: one access unit, Annex B */
	uint32_t bytes;                 /* in: 0: drain */
	uint32_t tag;                   /* in: comes back with its picture */
	uint64_t y, uv;                 /* in, copies: where a shown picture's planes go */
	uint32_t y_stride, uv_stride;   /* in */
	uint32_t shown;                 /* out: there is a picture to show */
	uint32_t shown_tag;             /* out */
	uint32_t width, height;         /* out */
	uint32_t finished;              /* out: drained */
	uint32_t room_width;            /* in, copies: the most the planes can hold; ERANGE if the picture is larger */
	uint32_t room_height;           /* in */
	uint32_t surface;               /* in, zero copy: the IOSurface this unit is decoded into */
	int32_t slot;                   /* out, zero copy: the slot it went to, -1 none; the client keeps it until `used` lets go */
	int32_t shown_slot;             /* out, zero copy: the slot of the picture to show */
	uint32_t used;                  /* out, zero copy: the slots the decoder keeps */
};

#define HAKIOS_MFC_OPEN         _IOWR('M', 1, struct hakios_mfc_open)
#define HAKIOS_MFC_DECODE       _IOWR('M', 2, struct hakios_mfc_decode)

struct hakios_mfc_encode_open {
	uint32_t width, height;         /* even; 1920x1088 at most, or as many macroblocks upright */
	uint32_t fps, bitrate, gop;     /* gop: pictures from an IDR picture to the next */
	uint32_t profile, level;        /* 0 baseline, 1 main, 2 high; 31, 40... (0: chosen) */
	uint32_t signal;                /* 0, or 1 << 31 | full range << 25 | 1 << 24 | primaries << 16 | transfer << 8 | matrix */
	uint64_t header;                /* room of HAKIOS_MFC_HEADER bytes: the parameter sets */
	uint32_t header_bytes;          /* out */
	uint32_t reserved;
};
#define HAKIOS_MFC_HEADER       256

struct hakios_mfc_encode {
	uint64_t y, uv, out;            /* NV12 in, the unit out */
	uint32_t y_stride, uv_stride;
	uint32_t room;                  /* at `out` */
	uint32_t force_idr;
	uint32_t bitrate;               /* 0: as it was */
	uint32_t bytes, type;           /* out: type 1 I (always IDR), 2 P, 0 or 4 nothing */
	uint32_t us_copy, us_block;     /* out: times */
	uint32_t reserved;
};

#define HAKIOS_MFC_ENCODE_OPEN  _IOWR('M', 3, struct hakios_mfc_encode_open)
#define HAKIOS_MFC_ENCODE       _IOWR('M', 4, struct hakios_mfc_encode)

#endif /* _SYS_HAKIOS_MFC_H_ */
