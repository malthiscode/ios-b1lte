/*
 * The Galaxy S10's (beyond1lte) hardware video decoder, the Exynos 9820's MFC v13: H.264 and HEVC, 8 bits, for
 * /dev/hakios-mfc (include/board/mfc.h), which a VideoToolbox decoder in videocodecd is to use; and its H.264 encoder, for
 * the camera's videos.
 *
 * Ported from Scion-Project/hackios-xnu-kernel, drivers/gpu/hakios.exynos_mfc.c (the Galaxy S9's, MFC v10, APSL-2.0,
 * Copyright (c) 2026 the HakiOS contributors), where the protocol with the firmware is explained at length and was seen to
 * work: the commands, the instance and the slots are that file's. Every register it uses is in the 9820's mfc_regs.h with
 * the same meaning. What is the S10's here is from LineageOS android_kernel_samsung_exynos9820 @ a412cfa (GPL-2.0, read as
 * data, nothing copied): exynos9820-mfc.dtsi, exynos9820-sysmmu.dtsi, cal-if/exynos9820 (flexpmu_cal_local, cmucal-sfr),
 * exynos-iommu.h and -reg.h. The planes' spare bytes were found by danstronics/ios27-s9plus-exynos on the Galaxy S9+.
 * The encoder's order of commands and most of its values are that project's too (bsd/dev/hakios.mfc_enc.h, APSL-2.0); each
 * register and size was compared with the 9820's mfc_regs.h, mfc_enc_param.c, mfc_macros.h and enc_param_val in its device tree.
 * Documentation/OPEN_QUESTIONS-video.md has what is not proven.
 *
 * Nothing is read or written at boot. The block is first touched when a program opens the device or the sysctl is set:
 *
 *   kern.hakios.mfc=1    a look: the domain, the clocks, the version register, the SysMMUs. Said before each read that
 *                        could hang the bus, so that the loader's log tells where it stopped.
 *   kern.hakios.mfc=2    ... and the firmware started
 *   kern.hakios.mfc=3    ... and /private/var/mfc/test.264 decoded, each picture's CRC-32 (NV12, the shown part) compared
 *                        with /private/var/mfc/test.264.crc (eight hex digits a line, in the order shown)
 *   kern.hakios.mfc=4    the same of test.265
 *   +10 (13, 14)         into scattered memory through the SysMMU, instead of one piece below 4 GB
 *   kern.hakios.mfc=5    the power domain switched off and on again, and the firmware started: to be tried before s10_mfc=12
 *   kern.hakios.mfc=6    30 pictures drawn here, encoded at 640x360, and the stream given to the decoder: how far each is from
 *                        what was drawn; 16 the same at 1920x1080
 *   read                 0 nothing asked yet, 1 the last one went well, 2 it runs, -1 it failed: the log says why
 *
 * The firmware, mfc_fw.bin, is Samsung's, from the phone's own VENDOR partition; never in the repository. It is read when
 * it is first wanted: /private/var/mfc/mfc_fw.bin, put there over USB for a try, or else the RAM disk's fw/mfc_fw.bin.
 *
 * Memory: +98 to +128 MB of the loader's window below 4 GB (lowdma=; Wi-Fi ends before +98 MB), mapped cached: the
 * firmware, its contexts, the stream, what it keeps of each picture. The pictures are IOSurfaces of any memory, seen by the
 * block through its two SysMMUs: 16 MB of addresses a slot from 0x10000000 on, the window at its own address.
 *
 * Anything unexpected leaves the block alone until the next boot (`dead`): the device then says EIO, and VideoToolbox has
 * its software decoder. The power domain is used as the bootloader leaves it, on.
 *
 * With 10 more in s10_mfc, two things of Samsung's: the block's rate follows the picture's size, among the rates its device
 * tree has for each load (through the APM's firmware, which sets the voltage: mali.c's hakios_s10_rate(), with s10_dvfs), and
 * its clocks and power domain go off after IDLE_SECONDS without a client, in the order of its CAL (flexpmu_cal_local's
 * mfc_save and mfc_off, pmucal_local.c); the firmware is started anew for the next.
 *
 * Boot-arg:
 *   s10_mfc=N    0 (default) none of this; 1 only kern.hakios.mfc=1; 2 all, and /dev/hakios-mfc for H.264; 3 for HEVC too;
 *                12 and 13 the same with the rate and the power domain switched
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/crc.h>
#include <libkern/libkern.h>
#include <machine/machine_routines.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <sys/board/mfc.h>
#include <sys/conf.h>
#include <sys/kauth.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/vnode.h>
#include <sys/vnode_internal.h>
#include <vm/memory_types.h>
#include "kernel.h"
#include "board.h"
#include "cache.h"
#include "log.h"
#include "s10_i2c.h"
#include "s10_mfc_calc.h"
#include "time.h"

#define MFC_PA                  0x188D0000ull
#define PMU_PA                  0x15860000ull
#define PMU_MFC_CONFIG          0x2600          /* bit 0: on */
#define PMU_MFC_STATUS          0x2604
#define CMU_TOP_PA              0x1A240000ull
#define TOP_MUX                 0x109C          /* CLKCMU_MFC_MFC */
#define TOP_DIV                 0x188C
#define TOP_GATE                0x20A8
#define GATE_MANUAL             (1u << 20)
#define GATE_ON                 (1u << 21)
#define CMU_MFC_PA              0x18800000ull
#define MFC_USER                0x0100          /* bit 4: CMU_TOP's clock, not the oscillator's; bit 7: busy */
#define MFC_QCH_FIRST           0x300C
#define MFC_QCH_LAST            0x305C          /* (the next, the Wi-Fi display's, has a clock of its own) */
#define MFC_QCH                 0x3030
#define QCH_STATE               0x4000          /* a Q-channel's state, from its control */
#define QCH_REQUEST             (1u << 1)
#define MFC_BUSP_DIV            0x1804
#define MFC_CMU_OPTION          0x0800
#define SYSREG_MFC_PA           0x18810000ull
#define SYSREG_DRCG             0x0104
#define SYSREG_MEMCLK           0x0108
#define DOMAIN_SMC              0x82000410u     /* EL3's save (0) and restore (1) of the domain's firewall: Samsung's PREPARE_PD_ONOFF */
#define DOMAIN_FIREWALL         0x18820204u     /* pd-mfc's need_smc */
#define RATE_VCLK               14              /* devfreq_mfc's cal_id, 0x0b04000e */
#define IDLE_SECONDS            10
#define MFC_VERSION_S10         0x1300

static const uint64_t mmu_pa[2] = { 0x18890000ull, 0x188B0000ull };
#define MMU_CTRL                0x000           /* 0: addresses pass; 5: translated */
#define MMU_CFG                 0x004
#define MMU_CFG_CLEAR           0x301F1F8Cu
#define MMU_CFG_QOS15           (1u << 11 | 15u << 7)
#define MMU_TABLE               0x00C
#define MMU_FLUSH               0x010
#define MMU_FLUSH_RANGE         0x018
#define MMU_FLUSH_START         0x020
#define MMU_FLUSH_END           0x024
#define MMU_VERSION             0x034
#define MMU_FAULT               0x060
#define MMU_FAULT_ADDRESS       0x070
#define MMU_FAULT_INFO          0x078
#define MMU_TLB0_CFG            0x2004
#define MMU_TLB_BL8             (3u << 5)

/* the block's registers and the firmware's commands: as Scion's driver has them */
#define RISC_ON                 0x0000
#define RISC2HOST_INT           0x003C
#define HOST2RISC_INT           0x0044
#define RISC_BASE_ADDRESS       0x0054
#define MFC_RESET               0x1070
#define HOST2RISC_CMD           0x1100
#define RISC2HOST_CMD           0x1104
#define MFC_BUS_STATUS          0x7018          /* 0: nothing of the block's is on the bus */
#define MFC_OFF                 0x7120
#define SHARED_FIRST            0xF000          /* 1024 words, cleared before a start */
#define FW_VERSION              0xF000
#define INSTANCE_ID             0xF008
#define CODEC_TYPE              0xF00C
#define CONTEXT_MEM_ADDR        0xF014
#define CONTEXT_MEM_SIZE        0xF018
#define PIXEL_FORMAT            0xF020
#define MFC_VERSION             0xF028
#define DEC_TIMEOUT_VALUE       0xF03C
#define RET_INSTANCE_ID         0xF070
#define ERROR_CODE              0xF074
#define D_CRC_CTRL              0xF0B0
#define D_DEC_OPTIONS           0xF0B4
#define D_DISPLAY_DELAY         0xF0B8
#define D_SEI_ENABLE            0xF0C4
#define D_MIN_NUM_DPB           0xF0F0
#define D_MIN_FIRST_PLANE       0xF0F4
#define D_MIN_SECOND_PLANE      0xF0F8
#define D_MIN_NUM_MV            0xF100
#define D_MIN_SCRATCH           0xF108
#define D_NUM_DPB               0xF130
#define D_NUM_MV                0xF134
#define D_FIRST_STRIDE          0xF138
#define D_SECOND_STRIDE         0xF13C
#define D_FIRST_SIZE            0xF144
#define D_SECOND_SIZE           0xF148
#define D_MV_SIZE               0xF150
#define D_INIT_OPTIONS          0xF154
#define D_FIRST_DPB0            0xF160
#define D_SECOND_DPB0           0xF260
#define D_MV0                   0xF460
#define D_SCRATCH_ADDR          0xF560
#define D_SCRATCH_SIZE          0xF564
#define D_NAL_OPTIONS           0xF5AC
#define D_CPB_ADDR              0xF5B0
#define D_CPB_SIZE              0xF5B4
#define D_AVAILABLE_UPPER       0xF5B8
#define D_AVAILABLE_LOWER       0xF5BC
#define D_CPB_OFFSET            0xF5C0
#define D_SLICE_IF              0xF5C4
#define D_PICTURE_TAG           0xF5C8
#define D_STREAM_SIZE           0xF5D0
#define D_DYNAMIC_UPPER         0xF5D4
#define D_DYNAMIC_LOWER         0xF5D8
#define D_DISPLAY_WIDTH         0xF600
#define D_DISPLAY_HEIGHT        0xF604
#define D_DISPLAY_STATUS        0xF608
#define D_DISPLAY_FIRST         0xF60C
#define D_DISPLAY_CROP1         0xF61C
#define D_DISPLAY_CROP2         0xF620
#define D_DECODED_STATUS        0xF644
#define D_DECODED_FIRST         0xF648
#define D_DECODED_NAL_SIZE      0xF664
#define D_RET_TAG_TOP           0xF674
#define D_USED_LOWER            0xF724

/* the encoder's */
#define E_CROPPED_WIDTH         0xF778
#define E_CROPPED_HEIGHT        0xF77C
#define E_PICTURE_PROFILE       0xF788          /* level << 8 | profile */
#define E_FIXED_QP              0xF794          /* B << 16 | P << 8 | I */
#define E_RC_CONFIG             0xF798
#define E_RC_QP_BOUND           0xF79C
#define E_RC_QP_BOUND_PB        0xF7A0
#define E_RC_MODE               0xF7A4
#define E_MV_HOR_RANGE          0xF7B4
#define E_MV_VER_RANGE          0xF7B8
#define E_VIDEO_SIGNAL          0xF7C4
#define E_SAO_WEIGHT1           0xF7CC          /* (the last of the first run of parameters) */
#define E_NUM_DPB               0xF890
#define E_MIN_SCRATCH           0xF894
#define E_LUMA_DPB              0xF8C0
#define E_CHROMA_DPB            0xF904
#define E_ME_BUFFER             0xF948
#define E_SCRATCH_ADDR          0xF98C
#define E_SCRATCH_SIZE          0xF990
#define E_TMV0                  0xF994
#define E_TMV1                  0xF998
#define E_SOURCE_Y              0xF9E0
#define E_SOURCE_UV             0xF9E4
#define E_SOURCE_Y_STRIDE       0xF9EC
#define E_SOURCE_UV_STRIDE      0xF9F0
#define E_STREAM_ADDR           0xF9F8
#define E_STREAM_SIZE           0xF9FC
#define E_ROI_BUFFER            0xFA00
#define E_PARAM_CHANGE          0xFA04          /* bit 2: the bit rate */
#define E_GOP_CONFIG            0xFA0C
#define E_FRAME_INSERTION       0xFA1C          /* 1: an I picture */
#define E_FRAME_RATE            0xFA20          /* units a second << 16 | units a picture */
#define E_BIT_RATE              0xFA24
#define E_ROI_CTRL              0xFA2C
#define E_PICTURE_TAG           0xFA30
#define E_MAX_BIT_COUNT         0xFA38
#define E_MIN_BIT_COUNT         0xFA3C
#define E_STREAM_OFFSET         0xFA58
#define E_WEIGHT                0xFA60          /* (the last of the second run) */
#define E_BYTES                 0xFA80
#define E_SLICE_TYPE            0xFA84
#define E_ASPECT_RATIO          0xFB4C
#define E_H264_OPTIONS          0xFB54
#define E_NUM_T_LAYER           0xFBAC
#define E_LAYER_QP6             0xFBC8          /* (the last of the third run) */

#define H2R_SYS_INIT            1
#define H2R_OPEN_INSTANCE       2
#define H2R_SEQ_HEADER          3
#define H2R_INIT_BUFFERS        4
#define H2R_NAL_START           5
#define H2R_CLOSE_INSTANCE      6
#define H2R_LAST_FRAME          9
#define R2H_MASK                0x1FFFFu
#define R2H_SYS_INIT            1
#define R2H_OPEN_INSTANCE       2
#define R2H_SEQ_DONE            3
#define R2H_INIT_BUFFERS        4
#define R2H_CLOSE_INSTANCE      6
#define R2H_COMPLETE_SEQ        9
#define R2H_FW_STATUS           12
#define R2H_FRAME_DONE          13
#define R2H_FIELD_DONE          14
#define R2H_ERR                 32
#define CODEC_H264              0
#define CODEC_HEVC              17
#define CODEC_H264_ENCODER      20

#define WINDOW_OFFSET           (98ull << 20)
#define WINDOW_BYTES            (30u << 20)
#define FW_CODE                 (1u << 20)
#define DEV_CTX                 0x8000u
#define INST_CTX                (2u << 20)
#define CPB_SIZE                (6u << 20)
#define ENC_CTX                 0x19000u        /* h264_enc_ctx */
#define ENC_STREAM              (2u << 20)
#define ENC_REFERENCES          16u
#define MAX_SLOTS               32u
#define SLOT_IOVA               0x10000000u
#define SLOT_BYTES              (16u << 20)     /* (4096 x 2304 fits) */
#define PAGE_4K                 4096u
#define TEST_FILE_MAX           (64ull << 20)

#define FIRMWARE_TRIED          "/private/var/mfc/mfc_fw.bin"

extern int hakios_s10_rate(uint32_t vclk, uint32_t khz);         /* mali.c */
extern const uint8_t *hakios_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);

/* drivers/iokit/S10MfcSurface.cpp: an NV12 surface held, its planes in the kernel; and let go, its pixels new or not */
struct mfc_planes {
	uint8_t *y, *uv;
	uint32_t y_stride, uv_stride, y_bytes, uv_bytes;
};
extern void *hakios_mfc_surface_hold(uint32_t sid, struct mfc_planes *planes);
extern void hakios_mfc_surface_written(void *surface);
extern void hakios_mfc_surface_drop(void *surface);

static LCK_GRP_DECLARE(mfc_group, "s10-mfc");
static LCK_MTX_DECLARE(mfc_lock, &mfc_group);           /* the block, the instance, everything below */

static volatile uint8_t *regs, *pmu, *cmu_top, *cmu_mfc, *sysreg, *mmu[2];
static uint8_t *window;
static uint32_t window_pa, window_used, level;
static uint32_t *section_table, *page_table;            /* the SysMMU's; page_table: the slots', 512 tables of 256 entries */
static bool looked, running, translating, dead, in_use, saver;
static uint32_t last_error;

#define R(offset)               s10_rd(regs, (offset))
#define W(offset, value)        s10_wr(regs, (offset), (value))
#define PA(p)                   (window_pa + (uint32_t)((const uint8_t *)(p) - window))
#define CLEAN(p, bytes)         hakios_cache_clean((uintptr_t)(p), (uintptr_t)(p) + (bytes))
#define FLUSH(p, bytes)         hakios_cache_flush((uintptr_t)(p), (uintptr_t)(p) + (bytes))

/* ---- the block: a look, and its clocks held on ------------------------------------------------------------------ */

static struct {
	bool kept;
	uint32_t gate, user, qch[(MFC_QCH_LAST - MFC_QCH_FIRST) / 4 + 1], divider, option, drcg, memclk;
} found;                                                /* as the bootloader left it; the domain forgets all but the gate */

static uint64_t
domain_smc(uint64_t restore)
{
	register uint64_t x0 __asm__("x0") = DOMAIN_SMC, x1 __asm__("x1") = restore, x2 __asm__("x2") = DOMAIN_FIREWALL;
	register uint64_t x3 __asm__("x3") = 0;

	__asm__ volatile ("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
	    "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	return x0;
}

static bool
domain_switch(uint32_t on)
{
	s10_wr(pmu, PMU_MFC_CONFIG, (s10_rd(pmu, PMU_MFC_CONFIG) & ~1u) | on);
	for (uint64_t until = now_us() + 10000; (s10_rd(pmu, PMU_MFC_STATUS) & 1) != on; spin_us(10)) {
		if (now_us() > until) {
			hakios_say("s10_mfc: the domain does not go %s: config %#x status %#x\n", on ? "on" : "off", s10_rd(pmu, PMU_MFC_CONFIG),
			    s10_rd(pmu, PMU_MFC_STATUS));
			return false;
		}
	}
	return true;
}

/* the domain on again after power_off(). Until EL3 has restored its firewall, an access to the block is a fault: a panic */
static bool
domain_back(void)
{
	uint64_t said;

	if (!domain_switch(1)) {
		return false;
	}
	if ((said = domain_smc(1)) != 0) {
		hakios_say("s10_mfc: EL3 does not restore the domain's firewall (%#llx): nothing of it is touched\n", said);
		return false;
	}
	return true;
}

static bool
look(void)
{
	uint32_t version;
	bool again = found.kept;

	if (looked) {
		return true;
	}
	if (pmu == NULL) {
		cmu_top = (volatile uint8_t *)ml_io_map(CMU_TOP_PA, 0x4000);
		cmu_mfc = (volatile uint8_t *)ml_io_map(CMU_MFC_PA, 0x8000);
		sysreg = (volatile uint8_t *)ml_io_map(SYSREG_MFC_PA, 0x1000);
		regs = (volatile uint8_t *)ml_io_map(MFC_PA, 0x10000);
		mmu[0] = (volatile uint8_t *)ml_io_map(mmu_pa[0], 0x9000);
		mmu[1] = (volatile uint8_t *)ml_io_map(mmu_pa[1], 0x9000);
		pmu = (volatile uint8_t *)ml_io_map(PMU_PA, 0x3000);
	}
	if (pmu == NULL || cmu_top == NULL || cmu_mfc == NULL || sysreg == NULL || regs == NULL || mmu[0] == NULL || mmu[1] == NULL) {
		hakios_say("s10_mfc: the registers cannot be mapped\n");
		return false;
	}
	/* the PMU and CMU_TOP always answer; the rest only with the domain on and its clock running */
	hakios_say("s10_mfc: domain: config %#x status %#x (bit 0: on)\n", s10_rd(pmu, PMU_MFC_CONFIG), s10_rd(pmu, PMU_MFC_STATUS));
	if ((s10_rd(pmu, PMU_MFC_STATUS) & 1) == 0 && !again) {
		hakios_say("s10_mfc: the domain is off, and not by us: nothing more is read\n");
		return false;
	}
	if (!again) {
		found.gate = s10_rd(cmu_top, TOP_GATE);
	}
	hakios_say("s10_mfc: CMU_TOP: mux %#x divider %#x gate %#x; now CMU_MFC\n", s10_rd(cmu_top, TOP_MUX), s10_rd(cmu_top, TOP_DIV),
	    s10_rd(cmu_top, TOP_GATE));
	s10_wr(cmu_top, TOP_GATE, found.gate | GATE_MANUAL | GATE_ON);
	if (again) {
		if (!domain_back()) {
			dead = true;
			return false;
		}
		s10_wr(cmu_mfc, MFC_BUSP_DIV, found.divider);   /* (before the fast clock) */
	} else {
		found.user = s10_rd(cmu_mfc, MFC_USER);
		found.divider = s10_rd(cmu_mfc, MFC_BUSP_DIV);
		found.option = s10_rd(cmu_mfc, MFC_CMU_OPTION);
		for (uint32_t q = MFC_QCH_FIRST; q <= MFC_QCH_LAST; q += 4) {
			found.qch[(q - MFC_QCH_FIRST) / 4] = s10_rd(cmu_mfc, q);
		}
	}
	hakios_say("s10_mfc: CMU_MFC: user mux %#x, the MFC's Q-channel %#x state %#x\n", s10_rd(cmu_mfc, MFC_USER),
	    s10_rd(cmu_mfc, MFC_QCH), s10_rd(cmu_mfc, MFC_QCH + QCH_STATE));
	s10_wr(cmu_mfc, MFC_USER, found.user | 1u << 4);
	for (uint64_t until = now_us() + 1000; s10_rd(cmu_mfc, MFC_USER) & 1u << 7; spin_us(10)) {
		if (now_us() > until) {
			hakios_say("s10_mfc: the user mux stays busy (%#x): nothing more is read\n", s10_rd(cmu_mfc, MFC_USER));
			dead = true;
			return false;
		}
	}
	for (uint32_t q = MFC_QCH_FIRST; q <= MFC_QCH_LAST; q += 4) {
		s10_wr(cmu_mfc, q, found.qch[(q - MFC_QCH_FIRST) / 4] | QCH_REQUEST);
	}
	spin_us(100);
	if (again) {
		s10_wr(cmu_mfc, MFC_CMU_OPTION, found.option);
		s10_wr(sysreg, SYSREG_DRCG, found.drcg);
		s10_wr(sysreg, SYSREG_MEMCLK, found.memclk);
	} else {
		found.drcg = s10_rd(sysreg, SYSREG_DRCG);
		found.memclk = s10_rd(sysreg, SYSREG_MEMCLK);
		found.kept = true;
	}
	hakios_say("s10_mfc: clocks asked for: user mux %#x, Q-channel %#x state %#x; now the version register\n", s10_rd(cmu_mfc, MFC_USER),
	    s10_rd(cmu_mfc, MFC_QCH), s10_rd(cmu_mfc, MFC_QCH + QCH_STATE));
	version = R(MFC_VERSION);
	hakios_say("s10_mfc: version %#x (%#x expected), RISC %s; now the SysMMUs\n", version, MFC_VERSION_S10, R(RISC_ON) & 1 ? "on" : "off");
	for (unsigned i = 0; i < 2; i++) {
		hakios_say("s10_mfc: SysMMU %u: ctrl %#x cfg %#x version %#x fault %#x\n", i, s10_rd(mmu[i], MMU_CTRL), s10_rd(mmu[i], MMU_CFG),
		    s10_rd(mmu[i], MMU_VERSION), s10_rd(mmu[i], MMU_FAULT));
	}
	looked = true;
	return true;
}

/* the block's rate for so many macroblocks a second; the bootloader's 133 MHz stays when it cannot be asked for */
static void
rate_for(uint64_t macroblocks)
{
	static uint32_t now_khz = 134000;
	uint32_t khz = mfc_rate_khz(macroblocks);
	int error;

	if (!saver || khz == now_khz) {
		return;
	}
	error = hakios_s10_rate(RATE_VCLK, khz);
	if (error == 0) {
		now_khz = khz;
		sleep_us(1000);                                 /* (the APM's firmware does not say when it is done) */
	}
	hakios_say("s10_mfc: %u kHz asked for %llu macroblocks a second (error %d): CMU_TOP mux %#x divider %#x\n", khz, macroblocks, error,
	    s10_rd(cmu_top, TOP_MUX), s10_rd(cmu_top, TOP_DIV));
}

/* the clocks and the domain off; no instance is open. What the block knew is gone: look() and firmware_start() begin again */
static bool
power_off(void)
{
	uint64_t until = now_us() + 10000, said;

	if (!looked) {
		return true;
	}
	if (running) {
		while (R(MFC_BUS_STATUS) != 0) {
			if (now_us() > until) {
				hakios_say("s10_mfc: the block stays on the bus (%#x): not switched off\n", R(MFC_BUS_STATUS));
				return false;
			}
			spin_us(10);
		}
		W(RISC_ON, 0);
		W(MFC_OFF, 1);
	}
	for (unsigned i = 0; i < 2; i++) {
		s10_wr(mmu[i], MMU_CTRL, 0);
	}
	running = translating = looked = false;
	if ((said = domain_smc(0)) != 0) {
		hakios_say("s10_mfc: EL3 does not save the domain's firewall (%#llx): it stays on, and is not switched again\n", said);
		saver = false;
		found.kept = false;                             /* (still on: the next look takes it as it is) */
		return false;
	}
	for (uint32_t q = MFC_QCH_FIRST; q <= MFC_QCH_LAST; q += 4) {
		s10_wr(cmu_mfc, q, found.qch[(q - MFC_QCH_FIRST) / 4]);
	}
	if (!domain_switch(0)) {
		(void)domain_back();
		dead = true;
		return false;
	}
	s10_wr(cmu_top, TOP_GATE, found.gate);
	hakios_say("s10_mfc: the clocks and the domain are off: status %#x\n", s10_rd(pmu, PMU_MFC_STATUS));
	return true;
}

/* ---- the SysMMUs ------------------------------------------------------------------------------------------------- */

static void
mmu_start(void)
{
	uint32_t first = window_pa >> 20, last = (window_pa + WINDOW_BYTES - 1) >> 20;

	if (translating) {
		return;
	}
	/* the window at its own address: the firmware runs on as this is switched */
	for (uint32_t i = first; i <= last; i++) {
		section_table[i] = mfc_pte_section((uint64_t)i << 20);
	}
	for (uint32_t i = 0; i < MAX_SLOTS * (SLOT_BYTES >> 20); i++) {
		section_table[(SLOT_IOVA >> 20) + i] = mfc_pte_table(PA(page_table) + 1024 * i);
	}
	CLEAN(section_table, 4096 * 4);
	for (unsigned i = 0; i < 2; i++) {
		s10_wr(mmu[i], MMU_TLB0_CFG, MMU_TLB_BL8);
		s10_wr(mmu[i], MMU_CFG, (s10_rd(mmu[i], MMU_CFG) & ~MMU_CFG_CLEAR) | MMU_CFG_QOS15);
		s10_wr(mmu[i], MMU_TABLE, PA(section_table) >> 12);
		s10_wr(mmu[i], MMU_FLUSH, 1);
		s10_wr(mmu[i], MMU_CTRL, 5);
	}
	translating = true;
	hakios_say("s10_mfc: the SysMMUs translate: ctrl %#x %#x, tables at %#x\n", s10_rd(mmu[0], MMU_CTRL), s10_rd(mmu[1], MMU_CTRL),
	    PA(section_table));
}

/* `bytes` of the kernel's memory at `from` as slot `slot` (NULL: nothing there) */
static bool
slot_map(uint32_t slot, const uint8_t *from, uint32_t bytes)
{
	uint32_t *entry = page_table + slot * (SLOT_BYTES / PAGE_4K), iova = SLOT_IOVA + slot * SLOT_BYTES;
	bool whole = true;

	bytes = MIN(bytes, SLOT_BYTES);
	for (uint32_t at = 0; at < bytes; at += PAGE_4K) {
		uint64_t pa = from != NULL ? kvtophys((vm_offset_t)(from + at)) : 0;

		entry[at / PAGE_4K] = pa != 0 ? mfc_pte_page(pa & ~(uint64_t)(PAGE_4K - 1)) : 0;
		whole = whole && (pa != 0 || from == NULL);
	}
	CLEAN(entry, bytes / PAGE_4K * 4 + 4);
	for (unsigned i = 0; i < 2; i++) {
		s10_wr(mmu[i], MMU_FLUSH_START, iova);
		s10_wr(mmu[i], MMU_FLUSH_END, iova + bytes - 1);
		s10_wr(mmu[i], MMU_FLUSH_RANGE, 1);
		(void)s10_rd(mmu[i], MMU_CTRL);
	}
	return whole;
}

/* ---- the firmware's commands -------------------------------------------------------------------------------------- */

/* shortcut: polled each quarter of a millisecond, with the processor let go; the interrupt (SPI 338) when that shows in a measure */
static uint32_t
wait_answer(void)
{
	for (uint64_t until = now_us() + 2000000; now_us() < until; sleep_us(250)) {
		if (R(RISC2HOST_INT) != 0) {
			uint32_t answer = R(RISC2HOST_CMD) & R2H_MASK;

			last_error = R(ERROR_CODE);
			W(RISC2HOST_CMD, 0);
			W(RISC2HOST_INT, 0);
			return answer;
		}
	}
	dead = true;
	hakios_say("s10_mfc: no answer in 2 s: the block is left alone from now on. SysMMU faults %#x at %#x (%#x), %#x at %#x (%#x)\n",
	    s10_rd(mmu[0], MMU_FAULT), s10_rd(mmu[0], MMU_FAULT_ADDRESS), s10_rd(mmu[0], MMU_FAULT_INFO), s10_rd(mmu[1], MMU_FAULT),
	    s10_rd(mmu[1], MMU_FAULT_ADDRESS), s10_rd(mmu[1], MMU_FAULT_INFO));
	return 0;
}

static uint32_t
command(uint32_t number)
{
	W(RISC2HOST_CMD, 0);
	W(HOST2RISC_CMD, number);
	W(HOST2RISC_INT, 1);
	return wait_answer();
}

static int
expect(uint32_t number, uint32_t want, const char *what)
{
	uint32_t answer = command(number);

	if (answer != want) {
		hakios_say("s10_mfc: %s: answer %u, %u expected, error %#x\n", what, answer, want, last_error);
		return EIO;
	}
	return 0;
}

/* a whole file, of kalloc_data; NULL when it is not there, empty or larger than `most` */
static uint8_t *
file_read(const char *path, uint64_t most, uint32_t *bytes)
{
	vfs_context_t context = vfs_context_kernel();
	struct vnode_attr attributes;
	vnode_t vnode = NULLVP;
	uint8_t *data = NULL;
	int left = 0;

	if (vnode_lookup(path, 0, &vnode, context) != 0) {
		return NULL;
	}
	VATTR_INIT(&attributes);
	VATTR_WANTED(&attributes, va_data_size);
	if (vnode_getattr(vnode, &attributes, context) == 0 && attributes.va_data_size != 0 && attributes.va_data_size <= most) {
		*bytes = (uint32_t)attributes.va_data_size;
		data = kalloc_data(*bytes, Z_WAITOK);
	}
	if (data != NULL && (vn_rdwr(UIO_READ, vnode, (caddr_t)data, (int)*bytes, 0, UIO_SYSSPACE, 0, vfs_context_ucred(context), &left,
	    vfs_context_proc(context)) != 0 || left != 0)) {
		kfree_data(data, *bytes);
		data = NULL;
	}
	vnode_put(vnode);
	return data;
}

/* memory of the window, a stack: an instance's is given back whole when it closes; NULL when there is no more */
static uint8_t *
window_take(uint32_t bytes)
{
	uint32_t at = MFC_ROUND(window_used, 16384);

	if (bytes > WINDOW_BYTES || at > WINDOW_BYTES - bytes) {
		return NULL;
	}
	window_used = at + bytes;
	return window + at;
}

static bool
firmware_start(void)
{
	uint64_t base = 0, megabytes = 0, image_bytes = 0;
	const uint8_t *image = NULL;                    /* (the RAM disk's: not ours to free) */
	uint8_t *data, *code;
	uint32_t bytes = 0, tables = MAX_SLOTS * (SLOT_BYTES / PAGE_4K) * 4, date;

	if (running) {
		return true;
	}
	(void)PE_parse_boot_argn("lowdma", &base, sizeof(base));
	(void)PE_parse_boot_argn("lowdma_mb", &megabytes, sizeof(megabytes));
	if (base == 0 || WINDOW_OFFSET + WINDOW_BYTES > megabytes << 20 || base + WINDOW_OFFSET + WINDOW_BYTES > 0x100000000ull) {
		hakios_say("s10_mfc: no room in the loader's window (lowdma=%#llx lowdma_mb=%llu)\n", base, megabytes);
		return false;
	}
	data = file_read(FIRMWARE_TRIED, FW_CODE, &bytes);
	if (data == NULL) {
		image = hakios_image_file("fw", "mfc_fw.bin", &image_bytes, NULL);
		if (image == NULL || image_bytes == 0 || image_bytes > FW_CODE) {
			hakios_say("s10_mfc: no mfc_fw.bin of 1 MB at most at %s or in the RAM disk's fw/\n", FIRMWARE_TRIED);
			return false;
		}
		bytes = (uint32_t)image_bytes;
	}
	if (window == NULL) {
		window_pa = (uint32_t)(base + WINDOW_OFFSET);
		window = (uint8_t *)ml_io_map_unmappable(window_pa, WINDOW_BYTES, VM_WIMG_COPYBACK);
	}
	if (window == NULL) {
		hakios_say("s10_mfc: the window cannot be mapped\n");
		if (data != NULL) {
			kfree_data(data, bytes);
		}
		return false;
	}
	window_used = 0;
	code = window_take(FW_CODE + DEV_CTX);          /* the device's context right after the image, as Samsung's driver has it */
	section_table = (uint32_t *)(void *)window_take(4096 * 4);
	page_table = (uint32_t *)(void *)window_take(tables);
	bzero(window, window_used);
	memcpy(code, data != NULL ? data : image, bytes);
	if (data != NULL) {
		kfree_data(data, bytes);
	}
	FLUSH(window, window_used);
	for (unsigned i = 0; i < 2; i++) {
		s10_wr(mmu[i], MMU_CTRL, 0);            /* (as a bootloader may have left it: addresses pass) */
	}

	W(RISC2HOST_CMD, 0);
	W(HOST2RISC_CMD, 0);
	for (uint32_t i = 0; i < 1024; i++) {
		W(SHARED_FIRST + 4 * i, 0);
	}
	W(MFC_RESET, 0x1FFF);
	W(MFC_RESET, 0);
	W(RISC_BASE_ADDRESS, PA(code));
	W(RISC2HOST_CMD, 0);
	W(RISC2HOST_INT, 0);
	W(RISC_ON, 1);
	W(MFC_OFF, 0);
	if (wait_answer() != R2H_FW_STATUS) {
		hakios_say("s10_mfc: the firmware (%u bytes at %#x) does not start: error %#x\n", bytes, PA(code), last_error);
		dead = true;
		return false;
	}
	W(CONTEXT_MEM_ADDR, PA(code) + FW_CODE);
	W(CONTEXT_MEM_SIZE, DEV_CTX);
	if (expect(H2R_SYS_INIT, R2H_SYS_INIT, "SYS_INIT") != 0) {
		dead = true;
		return false;
	}
	date = R(FW_VERSION);
	hakios_say("s10_mfc: the firmware runs: %u bytes, dated %02x-%02x-%02x, version %#x\n", bytes, (date >> 16) & 0xFF, (date >> 8) & 0xFF,
	    date & 0xFF, R(MFC_VERSION));
	running = true;
	return true;
}

/* ---- an instance --------------------------------------------------------------------------------------------------- */

enum { IN_WINDOW, SCATTERED, SURFACES };                /* where the pictures are: the window, kalloc's memory, a client's surfaces */

struct slot {
	uint8_t *y, *uv;
	uint32_t y_dma;
	uint32_t mapped;                                /* bytes, through the SysMMU */
	void *surface;                                  /* held (SURFACES) */
};

static struct {
	bool open, buffers;
	unsigned where;
	uint32_t codec, number, width, height, crop_x, crop_y, crop_w, crop_h, stride, rows;
	uint32_t plane0, plane1, slots, mv_count, mv_bytes, scratch, mark;
	uint32_t warnings;
	uint32_t used, pending;                         /* slots still referenced; decoded and not yet shown (D_USED says nothing of those) */
	uint8_t *cpb;
	struct slot slot[MAX_SLOTS];
} I;

static void
slot_empty(uint32_t i)
{
	struct slot *s = &I.slot[i];

	if (s->mapped != 0) {
		(void)slot_map(i, NULL, s->mapped);
	}
	if (s->surface != NULL) {
		hakios_mfc_surface_drop(s->surface);
	} else if (s->mapped != 0) {
		kfree_data(s->y, s->mapped);
	}
	bzero(s, sizeof(*s));
}

static void
instance_close(void)
{
	if (!I.open) {
		return;
	}
	if (!dead) {
		W(INSTANCE_ID, I.number);
		(void)expect(H2R_CLOSE_INSTANCE, R2H_CLOSE_INSTANCE, "CLOSE_INSTANCE");
	}
	for (uint32_t i = 0; i < MAX_SLOTS; i++) {
		slot_empty(i);
	}
	window_used = I.mark;
	I.open = I.buffers = false;
}

static int
instance_open(uint32_t codec, unsigned where)
{
	uint32_t mark = window_used;
	uint8_t *context = window_take(INST_CTX);
	int error;

	bzero(&I, sizeof(I));
	I.mark = mark;
	I.cpb = window_take(CPB_SIZE);
	if (context == NULL || I.cpb == NULL) {
		window_used = mark;
		return ENOMEM;
	}
	if (where != IN_WINDOW) {
		mmu_start();
	}
	bzero(context, INST_CTX);
	FLUSH(context, INST_CTX);
	W(CODEC_TYPE, codec);
	W(CONTEXT_MEM_ADDR, PA(context));
	W(CONTEXT_MEM_SIZE, INST_CTX);
	W(D_CRC_CTRL, 0);
	if ((error = expect(H2R_OPEN_INSTANCE, R2H_OPEN_INSTANCE, "OPEN_INSTANCE")) != 0) {
		window_used = mark;
		return error;
	}
	I.number = R(RET_INSTANCE_ID);
	I.codec = codec;
	I.where = where;
	I.open = true;
	return 0;
}

static void
give_stream(uint32_t offset, uint32_t bytes)
{
	CLEAN(I.cpb + offset, bytes);
	W(D_STREAM_SIZE, bytes);
	W(D_CPB_ADDR, PA(I.cpb));
	W(D_CPB_SIZE, CPB_SIZE);
	W(D_CPB_OFFSET, offset);
	W(INSTANCE_ID, I.number);
}

/*
 * The parameter sets, at I.cpb: the picture's size and the memory wanted. *consumed: how much of them it took.
 * `at_once`: each picture is shown by the call that decoded it, in the stream's order, as VideoToolbox's clients expect of
 * a decoder: they put them in order themselves, and AVPlayer drains one that holds pictures back after its first.
 */
static int
instance_header(uint32_t bytes, bool at_once, uint32_t *consumed)
{
	struct mfc_picture p;
	uint32_t c1, c2, wanted;
	int error;

	/* concealment, reallocation, parse the PPS too; bit 3: the display delay counts */
	W(D_DEC_OPTIONS, 4u << 8 | 1u << 13 | 1u << 15 | (at_once ? 1u << 3 : 0));
	W(D_DISPLAY_DELAY, 0);
	W(PIXEL_FORMAT, 0);                                     /* NV12 */
	W(D_SEI_ENABLE, 1u << 2);
	give_stream(0, bytes);
	if ((error = expect(H2R_SEQ_HEADER, R2H_SEQ_DONE, "SEQ_HEADER")) != 0) {
		return error;
	}
	I.width = R(D_DISPLAY_WIDTH);
	I.height = R(D_DISPLAY_HEIGHT);
	*consumed = R(D_DECODED_NAL_SIZE);
	c1 = R(D_DISPLAY_CROP1);                                /* right << 16 | left */
	c2 = R(D_DISPLAY_CROP2);                                /* bottom << 16 | top */
	if (I.width == 0 || I.height == 0 || I.width > 4096 || I.height > 4096 || (c1 & 0xFFFF) + (c1 >> 16) >= I.width ||
	    (c2 & 0xFFFF) + (c2 >> 16) >= I.height || *consumed > bytes) {
		hakios_say("s10_mfc: a header of %ux%u, crop %#x %#x, %u of %u bytes, error %#x: not taken\n", I.width, I.height, c1, c2, *consumed,
		    bytes, last_error);
		return EINVAL;
	}
	I.crop_x = c1 & 0xFFFF;
	I.crop_y = c2 & 0xFFFF;
	I.crop_w = I.width - I.crop_x - (c1 >> 16);
	I.crop_h = I.height - I.crop_y - (c2 >> 16);
	c1 = R(D_MIN_FIRST_PLANE);
	c2 = R(D_MIN_SECOND_PLANE);
	if (c1 > SLOT_BYTES || c2 > SLOT_BYTES) {
		hakios_say("s10_mfc: planes of %u and %u bytes wanted: not taken\n", c1, c2);
		return ENOTSUP;
	}
	p = mfc_picture_layout(I.codec == CODEC_HEVC, I.width, I.height, c1, c2);
	I.stride = p.stride;
	I.plane0 = p.plane0;
	I.plane1 = p.plane1;
	I.rows = p.rows;
	I.mv_count = MIN(R(D_MIN_NUM_MV), MAX_SLOTS);
	I.mv_bytes = mfc_mv_bytes(I.codec == CODEC_HEVC, I.width, I.height);
	I.scratch = MFC_ROUND(R(D_MIN_SCRATCH), 256);
	wanted = R(D_MIN_NUM_DPB);
	I.slots = MIN(wanted + 3, MAX_SLOTS);
	hakios_say("s10_mfc: %s %ux%u, shown %ux%u at %u,%u: %u pictures of %u + %u (it wants %u), %u x %u of vectors, scratch %u\n",
	    I.codec == CODEC_H264 ? "H.264" : "HEVC", I.width, I.height, I.crop_w, I.crop_h, I.crop_x, I.crop_y, I.slots, I.plane0, I.plane1,
	    wanted, I.mv_count, I.mv_bytes, I.scratch);
	/* shortcut: taken for 60 a second, whatever the stream has (nobody says); at 30 a rate too many, when battery shows it */
	rate_for((uint64_t)((I.width + 15) / 16) * ((I.height + 15) / 16) * 60);
	return wanted > MAX_SLOTS || I.scratch > WINDOW_BYTES || I.plane0 > SLOT_BYTES || I.plane0 + I.plane1 > SLOT_BYTES ? ENOTSUP : 0;
}

static int
instance_buffers(void)
{
	uint32_t bytes = I.plane0 + I.plane1;
	uint8_t *own = window_take(I.scratch + I.mv_count * I.mv_bytes);
	int error;

	if (own == NULL) {
		hakios_say("s10_mfc: no room for the scratch and the vectors: %u of %u bytes used\n", window_used, WINDOW_BYTES);
		return ENOMEM;
	}
	/* (the block alone uses it from here: no line of the processor's may be written over it later) */
	FLUSH(own, I.scratch + I.mv_count * I.mv_bytes);
	for (uint32_t i = 0; I.where != SURFACES && i < I.slots; i++) {
		struct slot *s = &I.slot[i];

		s->y = I.where == IN_WINDOW ? window_take(bytes) : kalloc_data(round_page(bytes), Z_WAITOK);
		if (s->y == NULL) {
			hakios_say("s10_mfc: no memory for picture %u of %u, %u bytes\n", i, I.slots, bytes);
			return ENOMEM;
		}
		if (I.where == SCATTERED) {
			s->mapped = (uint32_t)round_page(bytes);
			if (!slot_map(i, s->y, s->mapped)) {
				return EFAULT;
			}
		}
		s->uv = s->y + I.plane0;
		s->y_dma = I.where == IN_WINDOW ? PA(s->y) : SLOT_IOVA + i * SLOT_BYTES;
		FLUSH(s->y, bytes);
	}
	W(D_NUM_DPB, I.slots);
	W(D_FIRST_SIZE, I.plane0);
	W(D_SECOND_SIZE, I.plane1);
	W(D_SCRATCH_ADDR, PA(own));
	W(D_SCRATCH_SIZE, I.scratch);
	W(D_MV_SIZE, I.mv_bytes);
	W(D_INIT_OPTIONS, 1u << 3);                             /* each picture's memory given with its unit */
	W(D_FIRST_STRIDE, I.stride);
	W(D_SECOND_STRIDE, I.stride);
	W(D_NUM_MV, I.mv_count);
	for (uint32_t i = 0; i < I.mv_count; i++) {
		W(D_MV0 + 4 * i, PA(own) + I.scratch + i * I.mv_bytes);
	}
	W(PIXEL_FORMAT, 0);
	W(INSTANCE_ID, I.number);
	if ((error = expect(H2R_INIT_BUFFERS, R2H_INIT_BUFFERS, "INIT_BUFFERS")) != 0) {
		return error;
	}
	I.buffers = true;
	return 0;
}

struct result {
	bool finished;
	int slot, shown;                                        /* -1: none */
	uint32_t tag;
};

/* the slot whose picture starts at `at`, or -1 */
static int
slot_at(uint32_t at)
{
	for (uint32_t i = 0; i < I.slots; i++) {
		if (I.slot[i].y != NULL && I.slot[i].y_dma == at) {
			return (int)i;
		}
	}
	return -1;
}

/* the client's surface as slot `i`. ENXIO: not one the block can write into; the client opens again, for copies */
static int
slot_surface(uint32_t i, uint32_t sid)
{
	struct slot *s = &I.slot[i];
	struct mfc_planes p;
	void *surface = hakios_mfc_surface_hold(sid, &p);
	uint32_t lead, gap, bytes;
	static unsigned told;

	if (surface == NULL) {
		return ENXIO;
	}
	gap = p.uv > p.y && p.uv - p.y < SLOT_BYTES ? (uint32_t)(p.uv - p.y) : 0;
	lead = (uint32_t)((uintptr_t)p.y & (PAGE_4K - 1));      /* (CoreVideo's own bytes come before the first plane) */
	bytes = lead + gap + I.plane1;
	if (p.y_stride != I.stride || p.uv_stride != I.stride || p.y_bytes < I.plane0 || p.uv_bytes < I.plane1 || gap < I.plane0 ||
	    (gap & 0xFF) != 0 || (lead & 0xFF) != 0 || bytes > SLOT_BYTES) {
		if (told++ < 4) {
			hakios_say("s10_mfc: surface %u is not of the shape wanted: %u and %u a row (%u), %u + %u bytes (%u + %u), %u apart, %u in\n", sid,
			    p.y_stride, p.uv_stride, I.stride, p.y_bytes, p.uv_bytes, I.plane0, I.plane1, gap, lead);
		}
		hakios_mfc_surface_drop(surface);
		return ENXIO;
	}
	s->surface = surface;
	s->y = p.y;
	s->uv = p.uv;
	s->y_dma = SLOT_IOVA + i * SLOT_BYTES + lead;
	s->mapped = MFC_ROUND(bytes, PAGE_4K);
	FLUSH(s->y, bytes - lead);                                   /* (nothing of the processor's may land on the picture) */
	if (!slot_map(i, s->y - lead, s->mapped)) {
		slot_empty(i);
		return ENXIO;
	}
	return 0;
}

/* one access unit at I.cpb + offset, or none and `last`: the drain */
static int
instance_decode(uint32_t offset, uint32_t bytes, uint32_t tag, bool last, uint32_t sid, struct result *r)
{
	uint32_t i, answer, status, decoded;
	int error, at;

	*r = (struct result){ .slot = -1, .shown = -1 };
	for (i = 0; i < I.slots && ((I.used | I.pending) & 1u << i); i++) {
	}
	if (i == I.slots) {
		/* (pictures the firmware will never show, after a broken unit: given up, or the stream stops here) */
		hakios_say("s10_mfc: every slot is taken (referenced %#x, to be shown %#x): those to be shown are given up\n", I.used, I.pending);
		I.pending = 0;
		for (i = 0; i < I.slots && (I.used & 1u << i); i++) {
		}
		if (i == I.slots) {
			return ENOSPC;
		}
	}
	if (I.where == SURFACES) {
		slot_empty(i);
		if ((error = slot_surface(i, sid)) != 0) {
			return error;
		}
	}
	W(D_FIRST_SIZE, I.plane0);
	W(D_SECOND_SIZE, I.plane1);
	W(D_FIRST_DPB0 + 4 * i, I.slot[i].y_dma);
	W(D_SECOND_DPB0 + 4 * i, I.slot[i].y_dma + (uint32_t)(I.slot[i].uv - I.slot[i].y));
	W(D_DYNAMIC_LOWER, 1u << i);
	W(D_DYNAMIC_UPPER, 0);
	W(D_AVAILABLE_LOWER, I.used | 1u << i);
	W(D_AVAILABLE_UPPER, 0);
	W(D_SLICE_IF, 0);
	W(D_NAL_OPTIONS, 0);
	W(DEC_TIMEOUT_VALUE, 200000000);
	W(D_PICTURE_TAG, tag);
	give_stream(offset, bytes);
	answer = command(last ? H2R_LAST_FRAME : H2R_NAL_START);
	if (answer == R2H_COMPLETE_SEQ) {
		r->finished = true;
		return 0;
	}
	if (answer != R2H_FRAME_DONE && answer != R2H_FIELD_DONE) {
		hakios_say("s10_mfc: a unit of %u bytes: answer %u, error %#x\n", bytes, answer, last_error);
		if (answer == R2H_ERR) {
			return EBADMSG;
		}
		dead = true;                                    /* (not what the protocol has: nothing after it is to be trusted) */
		return EIO;
	}
	if (last_error != 0 && I.warnings++ < 4) {
		hakios_say("s10_mfc: a unit of %u bytes decoded with a warning, %#x\n", bytes, last_error);
	}
	I.used = R(D_USED_LOWER);
	r->slot = (int)i;
	decoded = R(D_DECODED_STATUS) & 7;
	if (decoded <= 1 && (at = slot_at(R(D_DECODED_FIRST))) >= 0) {
		I.pending |= 1u << at;
	}
	status = R(D_DISPLAY_STATUS);
	if ((status >> 4) & 3) {
		hakios_say("s10_mfc: the stream changes size (status %#x): to be opened again\n", status);
		return ESTALE;
	}
	r->tag = R(D_RET_TAG_TOP);
	if ((status & 7) == 1 || (status & 7) == 2) {
		if ((at = slot_at(R(D_DISPLAY_FIRST))) < 0) {
			hakios_say("s10_mfc: a picture shown at %#x: not ours\n", R(D_DISPLAY_FIRST));
			return EIO;
		}
		I.pending &= ~(1u << at);
		r->shown = at;
		/* (what the processor guessed ahead while the block wrote) */
		FLUSH(I.slot[at].y, (uint32_t)(I.slot[at].uv - I.slot[at].y) + I.plane1);
		if (I.slot[at].surface != NULL) {
			hakios_mfc_surface_written(I.slot[at].surface);
		}
	}
	/* (this firmware never says COMPLETE_SEQ, as the S9's does: a drain that shows nothing has nothing left. boot-hw40) */
	r->finished = last && r->shown < 0;
	return 0;
}

/* surfaces the block has let go: unmapped and dropped. (Called once the shown one is the client's: its slot may go too) */
static void
slots_let_go(void)
{
	for (uint32_t i = 0; I.where == SURFACES && i < I.slots; i++) {
		if (I.slot[i].surface != NULL && !((I.used | I.pending) & 1u << i)) {
			slot_empty(i);
		}
	}
}

/* ---- the H.264 encoder ------------------------------------------------------------------------------------------------ */

static struct {
	bool open;
	uint32_t number, width, height, stride, bitrate, tag, mark, pictures;
	uint64_t bytes, us;
	uint8_t *y, *uv, *stream;
} E;

static void
encoder_close(void)
{
	if (!E.open) {
		return;
	}
	if (!dead) {
		W(INSTANCE_ID, E.number);
		(void)expect(H2R_CLOSE_INSTANCE, R2H_CLOSE_INSTANCE, "CLOSE_INSTANCE");
	}
	if (E.pictures != 0) {
		hakios_say("s10_mfc: the encoder closes: %u pictures, %llu bytes, %llu us each in the block\n", E.pictures, E.bytes, E.us / E.pictures);
	}
	window_used = E.mark;
	E.open = false;
}

static void
encoder_parameters(const struct hakios_mfc_encode_open *o)
{
	static const uint16_t runs[][2] = { { E_CROPPED_WIDTH, E_SAO_WEIGHT1 }, { E_ROI_BUFFER, E_WEIGHT }, { E_ASPECT_RATIO, E_LAYER_QP6 } };

	for (unsigned i = 0; i < 3; i++) {
		for (uint32_t at = runs[i][0]; at <= runs[i][1]; at += 4) {
			W(at, 0);
		}
	}
	W(PIXEL_FORMAT, 0);                                     /* NV12 */
	W(E_CROPPED_WIDTH, o->width);
	W(E_CROPPED_HEIGHT, o->height);
	W(E_PICTURE_PROFILE, (o->level != 0 ? o->level : mfc_h264_level(o->width, o->height, o->fps)) << 8 | o->profile);
	W(E_VIDEO_SIGNAL, o->signal);
	W(E_MV_HOR_RANGE, 0x100);
	W(E_MV_VER_RANGE, 0x100);
	W(E_ROI_CTRL, 0x3FD00);
	W(E_MAX_BIT_COUNT, 0x2710);
	W(E_MIN_BIT_COUNT, 0x3E8);
	W(E_NUM_T_LAYER, 0x78);
	/* a variable rate, by picture and by macroblock, from these quantizers and within those */
	W(E_FIXED_QP, 28u << 16 | 28u << 8 | 26);
	W(E_RC_CONFIG, 1u << 14 | 3u << 8 | 26);
	W(E_RC_MODE, 0x12);
	W(E_RC_QP_BOUND, 44u << 8 | 12);
	W(E_RC_QP_BOUND_PB, 44u << 24 | 12u << 16 | 46u << 8 | 12);
	W(E_GOP_CONFIG, 1u << 19 | o->gop);
	W(E_FRAME_RATE, o->fps << 16 | 1);
	W(E_BIT_RATE, o->bitrate);
	/* CABAC but in baseline, which is said to be constrained; high's 8x8 transforms */
	W(E_H264_OPTIONS, o->profile == 0 ? 1u << 26 : o->profile == 2 ? 1u | 3u << 12 : 1u);
}

static void
encoder_buffers(void)
{
	W(E_SOURCE_Y_STRIDE, E.stride);
	W(E_SOURCE_UV_STRIDE, E.stride);
	W(E_STREAM_ADDR, PA(E.stream));
	W(E_STREAM_SIZE, ENC_STREAM);
	W(E_STREAM_OFFSET, 0);
	W(INSTANCE_ID, E.number);
}

/* the parameter sets are at E.stream, o->header_bytes of them */
static int
encoder_open(struct hakios_mfc_encode_open *o)
{
	uint32_t mark = window_used, rows = MFC_ROUND(o->height, 16), references, scratch;
	struct mfc_reference size;
	uint8_t *context, *own;
	int error;

	if (o->width < 144 || o->height < 144 || ((o->width | o->height) & 1) != 0 || o->width > 1920 || o->height > 1920 ||
	    ((o->width + 15) / 16) * ((o->height + 15) / 16) > 8160 || o->fps == 0 || o->fps > 240 || o->bitrate < 10000 ||
	    o->bitrate > 100000000 || o->gop == 0 || o->gop > 0xFFFF || o->profile > 2 || o->level > 51) {
		return EINVAL;
	}
	bzero(&E, sizeof(E));
	E.mark = mark;
	E.width = o->width;
	E.height = o->height;
	E.stride = MFC_ROUND(o->width, 64);
	E.bitrate = o->bitrate;
	context = window_take(ENC_CTX);
	E.stream = window_take(ENC_STREAM);
	E.y = window_take(E.stride * rows + 256);
	E.uv = window_take(E.stride * rows / 2 + 256);
	if (context == NULL || E.stream == NULL || E.y == NULL || E.uv == NULL) {
		window_used = mark;
		return ENOMEM;
	}
	bzero(window + mark, window_used - mark);
	FLUSH(window + mark, window_used - mark);
	W(CODEC_TYPE, CODEC_H264_ENCODER);
	W(CONTEXT_MEM_ADDR, PA(context));
	W(CONTEXT_MEM_SIZE, ENC_CTX);
	if ((error = expect(H2R_OPEN_INSTANCE, R2H_OPEN_INSTANCE, "the encoder's OPEN_INSTANCE")) != 0) {
		window_used = mark;
		return error;
	}
	E.number = R(RET_INSTANCE_ID);
	E.open = true;
	encoder_parameters(o);
	encoder_buffers();
	if ((error = expect(H2R_SEQ_HEADER, R2H_SEQ_DONE, "the encoder's SEQ_HEADER")) != 0) {
		goto out;
	}
	o->header_bytes = R(E_BYTES);
	references = R(E_NUM_DPB);
	scratch = R(E_MIN_SCRATCH);
	size = mfc_reference_bytes(o->width, o->height);
	hakios_say("s10_mfc: the encoder: %ux%u at %u, %u bits a second, profile %u: a header of %u bytes, %u references of %u + %u + %u, scratch %u\n",
	    o->width, o->height, o->fps, o->bitrate, o->profile, o->header_bytes, references, size.luma, size.chroma, size.motion, scratch);
	if (o->header_bytes == 0 || o->header_bytes > HAKIOS_MFC_HEADER || references == 0 || references > ENC_REFERENCES ||
	    scratch == 0 || scratch > WINDOW_BYTES) {
		error = ENOTSUP;
		goto out;
	}
	FLUSH(E.stream, HAKIOS_MFC_HEADER);
	scratch = MFC_ROUND(scratch, 256);
	own = window_take(scratch + references * (size.luma + size.chroma + size.motion));
	if (own == NULL) {
		hakios_say("s10_mfc: no room for the encoder's references: %u of %u bytes used\n", window_used, WINDOW_BYTES);
		error = ENOMEM;
		goto out;
	}
	FLUSH(own, scratch + references * (size.luma + size.chroma + size.motion));
	W(E_SCRATCH_ADDR, PA(own));
	W(E_SCRATCH_SIZE, scratch);
	own += scratch;
	for (uint32_t i = 0; i < references; i++) {
		W(E_LUMA_DPB + 4 * i, PA(own) + i * size.luma);
		W(E_CHROMA_DPB + 4 * i, PA(own) + references * size.luma + i * size.chroma);
		W(E_ME_BUFFER + 4 * i, PA(own) + references * (size.luma + size.chroma) + i * size.motion);
	}
	own += references * (size.luma + size.chroma + size.motion);
	W(E_TMV0, PA(own));                                     /* (none of H.264's: where they would start, as Samsung's driver says) */
	W(E_TMV1, PA(own));
	W(INSTANCE_ID, E.number);
	if ((error = expect(H2R_INIT_BUFFERS, R2H_INIT_BUFFERS, "the encoder's INIT_BUFFERS")) == 0) {
		rate_for((uint64_t)((o->width + 15) / 16) * ((o->height + 15) / 16) * o->fps);
		return 0;
	}
out:
	encoder_close();
	return error;
}

/* the picture at E.y and E.uv; its unit is at E.stream, *bytes of it */
static int
encoder_picture(bool idr, uint32_t bitrate, uint32_t *bytes, uint32_t *type)
{
	uint64_t began = now_us();
	uint32_t answer;

	CLEAN(E.y, E.stride * MFC_ROUND(E.height, 16));
	CLEAN(E.uv, E.stride * MFC_ROUND(E.height, 16) / 2);
	W(E_SOURCE_Y, PA(E.y));
	W(E_SOURCE_UV, PA(E.uv));
	encoder_buffers();
	W(E_PICTURE_TAG, ++E.tag);
	W(E_FRAME_INSERTION, idr);
	if (bitrate >= 10000 && bitrate <= 100000000 && bitrate != E.bitrate) {
		E.bitrate = bitrate;
		W(E_BIT_RATE, bitrate);
		W(E_PARAM_CHANGE, 1u << 2);
	} else {
		W(E_PARAM_CHANGE, 0);
	}
	answer = command(H2R_NAL_START);
	if (answer != R2H_FRAME_DONE) {
		hakios_say("s10_mfc: a picture to encode: answer %u, error %#x\n", answer, last_error);
		dead = dead || answer != R2H_ERR;
		return EIO;
	}
	*bytes = R(E_BYTES);
	*type = R(E_SLICE_TYPE);
	if (*bytes > ENC_STREAM) {
		hakios_say("s10_mfc: a unit of %u bytes, more than its room\n", *bytes);
		return EIO;
	}
	FLUSH(E.stream, *bytes);
	E.us += now_us() - began;
	E.bytes += *bytes;
	E.pictures++;
	return 0;
}

/* ---- the test: a stream and its pictures' CRCs, from files ------------------------------------------------------------ */

static uint32_t
picture_crc(const struct slot *s)
{
	uint32_t crc = 0;

	for (uint32_t i = 0; i < I.crop_h; i++) {
		crc = crc32(crc, s->y + (i + I.crop_y) * I.stride + I.crop_x, I.crop_w);
	}
	for (uint32_t i = 0; i < I.crop_h / 2; i++) {
		crc = crc32(crc, s->uv + (i + I.crop_y / 2) * I.stride + (I.crop_x & ~1u), I.crop_w);
	}
	return crc;
}

static bool
crc_line(const uint8_t *text, uint32_t bytes, uint32_t line, uint32_t *crc)
{
	uint32_t at = line * 9;

	if (text == NULL || bytes < 8 || at > bytes - 8) {
		return false;
	}
	*crc = 0;
	for (unsigned i = 0; i < 8; i++) {
		uint8_t c = text[at + i];

		*crc = *crc << 4 | (c >= '0' && c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10u) % 16;
	}
	return true;
}

static bool
test_decode(bool hevc, unsigned where)
{
	const char *path = hevc ? "/private/var/mfc/test.265" : "/private/var/mfc/test.264";
	const char *sums = hevc ? "/private/var/mfc/test.265.crc" : "/private/var/mfc/test.264.crc";
	uint32_t bytes = 0, crc_bytes = 0, consumed = 0, units = 0, shown = 0, right = 0, wrong = 0, crc = 0, want = 0;
	uint8_t *stream = file_read(path, TEST_FILE_MAX, &bytes), *text = file_read(sums, 1u << 20, &crc_bytes);
	uint64_t spent = 0, longest = 0;
	struct result r = { .shown = -1 };
	size_t at = 0, end;
	int error = ENOENT;

	if (stream == NULL || text == NULL) {
		hakios_say("s10_mfc: %s or its .crc is not there\n", path);
		goto out;
	}
	end = mfc_unit_end(hevc, stream, bytes, 0);
	if (end > CPB_SIZE - 1024) {
		error = EFBIG;
		goto out;
	}
	if ((error = instance_open(hevc ? CODEC_HEVC : CODEC_H264, where)) != 0) {
		goto out;
	}
	memcpy(I.cpb, stream, end);
	if ((error = instance_header((uint32_t)end, false, &consumed)) != 0 || (error = instance_buffers()) != 0) {
		goto out;
	}
	at = consumed;                                          /* (the rest of the first unit is its picture) */
	while (error == 0 && !r.finished && units < 100000) {
		uint32_t unit = (uint32_t)(end - at);
		uint64_t began;

		if (unit > CPB_SIZE - 1024) {
			error = EFBIG;
			break;
		}
		memcpy(I.cpb, stream + at, unit);
		began = now_us();
		error = instance_decode(0, unit, units, unit == 0, 0, &r);
		began = now_us() - began;
		spent += began;
		longest = MAX(longest, began);
		units++;
		at = end;
		end = mfc_unit_end(hevc, stream, bytes, at);
		if (error == 0 && r.shown >= 0) {
			crc = picture_crc(&I.slot[r.shown]);
			if (crc_line(text, crc_bytes, shown, &want) && crc == want) {
				right++;
			} else if (wrong++ < 4) {
				hakios_say("s10_mfc: picture %u: CRC %08x, %08x expected\n", shown, crc, want);
			}
			shown++;
		}
	}
	hakios_say("s10_mfc: %s, %s: %u units, %u pictures shown, %u RIGHT, %u wrong, of %u in the list; %llu us in the block, the longest %llu "
	    "(error %d)\n", path, where == IN_WINDOW ? "one piece" : "through the SysMMU", units, shown, right, wrong, (crc_bytes + 1) / 9, spent,
	    longest, error);
out:
	if (error != 0) {
		hakios_say("s10_mfc: the test of %s stops: error %d\n", path, error);
	}
	instance_close();
	if (stream != NULL) {
		kfree_data(stream, bytes);
	}
	if (text != NULL) {
		kfree_data(text, crc_bytes);
	}
	return error == 0 && shown != 0 && right == shown && shown == (crc_bytes + 1) / 9;
}

#define DRAWN                   30u

/* the mean square of what differs between a decoded picture and the one drawn, in hundredths */
static uint32_t
picture_distance(const struct slot *s, uint32_t n)
{
	uint64_t sum = 0;

	for (uint32_t y = 0; y < I.crop_h; y++) {
		const uint8_t *luma = s->y + (y + I.crop_y) * I.stride + I.crop_x, *chroma = s->uv + (y / 2 + I.crop_y / 2) * I.stride + (I.crop_x & ~1u);

		for (uint32_t x = 0; x < I.crop_w; x++) {
			int d = luma[x] - mfc_test_luma(n, I.crop_w, I.crop_h, x, y), c = (y & 1) == 0 ? chroma[x] - mfc_test_chroma(x, y / 2) : 0;

			sum += (uint64_t)(d * d + c * c);
		}
	}
	return (uint32_t)(sum * 100 / (I.crop_w * I.crop_h * 3 / 2));
}

/* pictures drawn here, encoded, decoded again and compared */
static bool
test_encode(uint32_t width, uint32_t height)
{
	const uint32_t room = 8u << 20;
	struct hakios_mfc_encode_open o = { .width = width, .height = height, .fps = 30, .bitrate = width * height * 4, .gop = 15, .profile = 2 };
	uint32_t end[DRAWN], bytes = 0, used, type = 0, consumed = 0, shown = 0, keys = 0, worst = 0, distance, n = 0;
	uint8_t *stream = kalloc_data(room, Z_WAITOK);
	struct result r = { .shown = -1 };
	uint64_t us = 0;
	int error = ENOMEM;

	if (stream == NULL || (error = encoder_open(&o)) != 0) {
		goto out;
	}
	memcpy(stream, E.stream, o.header_bytes);
	bytes = o.header_bytes;
	for (n = 0; n < DRAWN; n++) {
		for (uint32_t y = 0; y < height; y++) {
			for (uint32_t x = 0; x < width; x++) {
				E.y[y * E.stride + x] = mfc_test_luma(n, width, height, x, y);
				if ((y & 1) == 0) {
					E.uv[y / 2 * E.stride + x] = mfc_test_chroma(x, y / 2);
				}
			}
		}
		if ((error = encoder_picture(false, 0, &used, &type)) != 0) {
			goto out;
		}
		if (used == 0 || used > room - bytes || (type != 1 && type != 2)) {
			hakios_say("s10_mfc: picture %u: %u bytes of type %u\n", n, used, type);
			error = EIO;
			goto out;
		}
		keys += type == 1;
		memcpy(stream + bytes, E.stream, used);
		bytes += used;
		end[n] = bytes;
	}
	us = E.us / DRAWN;
	encoder_close();

	if ((error = instance_open(CODEC_H264, SCATTERED)) != 0) {
		goto out;
	}
	memcpy(I.cpb, stream, end[0]);
	if ((error = instance_header(end[0], true, &consumed)) != 0 || (error = instance_buffers()) != 0) {
		goto out;
	}
	if (I.crop_w != width || I.crop_h != height) {
		error = ERANGE;
		goto out;
	}
	for (n = 0; error == 0 && shown < DRAWN && n < DRAWN; n++) {
		uint32_t from = n == 0 ? consumed : end[n - 1];

		memcpy(I.cpb, stream + from, end[n] - from);
		error = instance_decode(0, end[n] - from, n, false, 0, &r);
		if (error == 0 && r.shown >= 0) {
			distance = picture_distance(&I.slot[r.shown], shown++);
			worst = MAX(worst, distance);
		}
	}
	hakios_say("s10_mfc: %ux%u: %u pictures encoded, %u of them whole, %u bytes, %llu us each; %u decoded, the furthest %u.%02u from what was "
	    "drawn: %s\n", width, height, DRAWN, keys, bytes, us, shown, worst / 100, worst % 100, shown == DRAWN && keys == 2 && worst <= MFC_TEST_FAR ? "RIGHT" : "WRONG");
out:
	if (error != 0) {
		hakios_say("s10_mfc: the encoder's test stops at picture %u: error %d\n", n, error);
	}
	encoder_close();
	instance_close();
	if (stream != NULL) {
		kfree_data(stream, room);
	}
	return error == 0 && shown == DRAWN && keys == 2 && worst <= MFC_TEST_FAR;
}

static int asked, outcome;
static thread_call_t idle_call;

/* nobody has the block any more */
static void
idle_begins(void)
{
	uint64_t deadline;

	if (saver && looked && !dead) {
		rate_for(0);
		clock_interval_to_deadline(IDLE_SECONDS, NSEC_PER_SEC, &deadline);
		thread_call_enter_delayed(idle_call, deadline);
	}
}

static void
idle_ends(__unused thread_call_param_t a, __unused thread_call_param_t b)
{
	lck_mtx_lock(&mfc_lock);
	if (saver && !in_use && !dead) {
		(void)power_off();
	}
	lck_mtx_unlock(&mfc_lock);
}

static void
ask_thread(__unused void *parameter, __unused wait_result_t result)
{
	bool good = false;

	lck_mtx_lock(&mfc_lock);
	if (dead || in_use) {
		hakios_say("s10_mfc: %s\n", dead ? "the block is left alone until the next boot" : "a program has it");
	} else {
		good = look() && (asked != 5 || (power_off() && look())) && (asked == 1 || firmware_start());
		if (good && (asked % 10 == 3 || asked % 10 == 4)) {
			good = test_decode(asked % 10 == 4, asked > 10 ? SCATTERED : IN_WINDOW);
		} else if (good && asked % 10 == 6) {
			good = asked > 10 ? test_encode(1920, 1080) : test_encode(640, 360);
		}
		idle_begins();
	}
	outcome = good ? 1 : -1;
	lck_mtx_unlock(&mfc_lock);
	thread_terminate(current_thread());
}

/* (in a thread of its own: the USB console waits for a sysctl, and the link with it) */
static int
sysctl_mfc SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	thread_t thread;
	int value = outcome, changed = 0;
	int error = sysctl_io_number(req, value, sizeof(value), &value, &changed);

	if (error != 0 || !changed) {
		return error;
	}
	if (level == 0) {
		return ENXIO;
	}
	if (value != 1 && (level < 2 || (value != 2 && value != 3 && value != 4 && value != 5 && value != 6 && value != 13 && value != 14 && value != 16))) {
		return EINVAL;
	}
	lck_mtx_lock(&mfc_lock);
	if (outcome == 2) {
		error = EBUSY;
	} else {
		asked = value;
		outcome = 2;
		if (kernel_thread_start(ask_thread, NULL, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		} else {
			outcome = -1;
			error = ENOMEM;
		}
	}
	lck_mtx_unlock(&mfc_lock);
	return error;
}

SYSCTL_DECL(_kern_hakios);
SYSCTL_PROC(_kern_hakios, OID_AUTO, mfc, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, NULL, 0, sysctl_mfc, "I",
    "the video decoder: 1 a look, 2 its firmware, 3 and 4 a test, 5 off and on, 6 the encoder (board/s10_mfc.c)");

/* ---- /dev/hakios-mfc ----------------------------------------------------------------------------------------------------- */

static int
mfc_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	int error = 0;

	lck_mtx_lock(&mfc_lock);
	if (dead) {
		error = EIO;
	} else if (in_use) {
		error = EBUSY;                                  /* one client: VideoToolbox's next session stays in software */
	} else if (!look() || !firmware_start()) {
		error = EIO;
	} else {
		in_use = true;
	}
	lck_mtx_unlock(&mfc_lock);
	return error;
}

static int
mfc_close(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	lck_mtx_lock(&mfc_lock);
	instance_close();
	encoder_close();
	in_use = false;
	idle_begins();
	lck_mtx_unlock(&mfc_lock);
	return 0;
}

static int
copy_picture(const struct slot *s, const struct hakios_mfc_decode *d)
{
	int error = 0;

	if (d->y == 0 || d->uv == 0 || d->y_stride < I.crop_w || d->uv_stride < I.crop_w) {
		return EINVAL;
	}
	if (I.crop_w > d->room_width || I.crop_h > d->room_height) {
		return ERANGE;
	}
	for (uint32_t i = 0; i < I.crop_h && error == 0; i++) {
		error = copyout(s->y + (i + I.crop_y) * I.stride + I.crop_x, (user_addr_t)(d->y + (uint64_t)i * d->y_stride), I.crop_w);
	}
	for (uint32_t i = 0; i < I.crop_h / 2 && error == 0; i++) {
		error = copyout(s->uv + (i + I.crop_y / 2) * I.stride + (I.crop_x & ~1u), (user_addr_t)(d->uv + (uint64_t)i * d->uv_stride), I.crop_w);
	}
	return error;
}

static int
request_open(struct hakios_mfc_open *o)
{
	bool surfaces = (o->flags & HAKIOS_MFC_ZERO_COPY) != 0;
	uint32_t consumed = 0;
	int error;

	instance_close();
	encoder_close();
	if (o->codec > HAKIOS_MFC_HEVC || (o->codec == HAKIOS_MFC_HEVC && level < 3)) {
		return ENOTSUP;
	}
	if (o->header_bytes == 0 || o->header_bytes > CPB_SIZE - 1024) {
		return EINVAL;
	}
	if ((error = instance_open(o->codec == HAKIOS_MFC_H264 ? CODEC_H264 : CODEC_HEVC, surfaces ? SURFACES : SCATTERED)) == 0 &&
	    (error = copyin((user_addr_t)o->header, I.cpb, o->header_bytes)) == 0 && (error = instance_header(o->header_bytes, true, &consumed)) == 0) {
		if (surfaces && (I.crop_x != 0 || I.crop_y != 0)) {
			I.where = SCATTERED;                    /* (a surface's picture starts at its first byte) */
		}
		error = instance_buffers();
	}
	if (error != 0) {
		instance_close();
		return error;
	}
	o->width = I.crop_w;
	o->height = I.crop_h;
	o->flags = I.where == SURFACES ? HAKIOS_MFC_ZERO_COPY : 0;
	o->stride = I.stride;
	o->rows = I.rows;
	return 0;
}

static int
request_decode(struct hakios_mfc_decode *d)
{
	struct result r;
	int error;

	d->shown = d->finished = 0;
	d->slot = d->shown_slot = -1;
	if (!I.open || !I.buffers) {
		return ENXIO;
	}
	if (d->bytes > CPB_SIZE - 1024) {
		return EFBIG;
	}
	if (d->bytes != 0 && (error = copyin((user_addr_t)d->stream, I.cpb, d->bytes)) != 0) {
		return error;
	}
	if ((error = instance_decode(0, d->bytes, d->tag, d->bytes == 0, d->surface, &r)) != 0) {
		return error;
	}
	d->finished = r.finished;
	d->slot = r.slot;
	d->shown_slot = r.shown;
	d->used = I.used | I.pending;
	if (r.shown >= 0) {
		d->shown = 1;
		d->shown_tag = r.tag;
		d->width = I.crop_w;
		d->height = I.crop_h;
		if (I.where != SURFACES) {
			error = copy_picture(&I.slot[r.shown], d);
		}
	}
	slots_let_go();
	return error;
}

static int
request_encode_open(struct hakios_mfc_encode_open *o)
{
	int error;

	instance_close();
	encoder_close();
	o->header_bytes = 0;
	if ((error = encoder_open(o)) == 0 && (error = copyout(E.stream, (user_addr_t)o->header, o->header_bytes)) != 0) {
		encoder_close();
	}
	return error;
}

/* shortcut: each picture is copied into the window, 3 MB at 1080p; the client's surface through the SysMMU when us_copy shows */
static int
plane_in(uint64_t from, uint32_t stride, uint8_t *to, uint32_t rows)
{
	int error = stride < E.width ? EINVAL : 0;

	for (uint32_t i = 0; i < rows && error == 0; i++) {
		error = copyin((user_addr_t)(from + (uint64_t)i * stride), to + i * E.stride, E.width);
	}
	return error;
}

static int
request_encode(struct hakios_mfc_encode *f)
{
	uint64_t began = now_us(), copied;
	int error;

	f->bytes = f->type = 0;
	if (!E.open) {
		return ENXIO;
	}
	if ((error = plane_in(f->y, f->y_stride, E.y, E.height)) != 0 || (error = plane_in(f->uv, f->uv_stride, E.uv, E.height / 2)) != 0) {
		return error;
	}
	copied = now_us();
	if ((error = encoder_picture(f->force_idr != 0, f->bitrate, &f->bytes, &f->type)) != 0) {
		return error;
	}
	f->us_copy = (uint32_t)(copied - began);
	f->us_block = (uint32_t)(now_us() - copied);
	if (f->bytes > f->room) {
		return EFBIG;
	}
	return f->bytes != 0 ? copyout(E.stream, (user_addr_t)f->out, f->bytes) : 0;
}

static int
mfc_ioctl(__unused dev_t dev, u_long cmd, caddr_t data, __unused int flag, __unused struct proc *p)
{
	int error;

	lck_mtx_lock(&mfc_lock);
	if (dead) {
		error = EIO;
	} else if (cmd == HAKIOS_MFC_OPEN) {
		error = request_open((struct hakios_mfc_open *)(void *)data);
	} else if (cmd == HAKIOS_MFC_DECODE) {
		error = request_decode((struct hakios_mfc_decode *)(void *)data);
	} else if (cmd == HAKIOS_MFC_ENCODE_OPEN) {
		error = request_encode_open((struct hakios_mfc_encode_open *)(void *)data);
	} else if (cmd == HAKIOS_MFC_ENCODE) {
		error = request_encode((struct hakios_mfc_encode *)(void *)data);
	} else {
		error = ENOTTY;
	}
	lck_mtx_unlock(&mfc_lock);
	return error;
}

static const struct cdevsw mfc_cdevsw = {
	.d_open = mfc_open, .d_close = mfc_close, .d_read = eno_rdwrt, .d_write = eno_rdwrt, .d_ioctl = mfc_ioctl, .d_stop = eno_stop,
	.d_reset = eno_reset, .d_select = eno_select, .d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

void hakios_s10_mfc_init(void);
void
hakios_s10_mfc_init(void)
{
	const struct hakios_board *b = hakios_board();
	uint32_t on = 0;
	int major;

	if (!PE_parse_boot_argn("s10_mfc", &on, sizeof(on)) || on == 0 || b == NULL || b->name == NULL || strcmp(b->name, "beyond1lte") != 0) {
		return;
	}
	level = on % 10;
	saver = on >= 10;
	idle_call = thread_call_allocate(idle_ends, NULL);
	saver = saver && idle_call != NULL;
	if (level >= 2) {
		major = cdevsw_add(-1, &mfc_cdevsw);
		if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-mfc") == NULL) {
			hakios_say("s10_mfc: /dev/hakios-mfc cannot be made\n");
		}
	}
	hakios_say("s10_mfc: s10_mfc=%u: nothing is touched before kern.hakios.mfc is set%s\n", on, level >= 2 ? " or /dev/hakios-mfc opened" : "");
}
