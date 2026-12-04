/*
 * B1L-0376: the Exynos 9820's (Galaxy S10, beyond1lte) side of the USB device link (redwood_dwc3.c, from Jesvi-iOS):
 * the USB 2.0 PHY brought up in device mode. Built on Jesvi-iOS's redwood_exynos990_usb.c (APSL 2.0), checked against
 * the 9820's own facts:
 *   - S10 DTS: DWC3 usb@10C00000; USBCON (phy@10B00000, first range 0x200); PMU USBDRD_PHY_CTRL at +0x72C, mask bit 0
 *     (pmu_mask 0 -> BIT(0)); is_not_vbus_pad 1 (VBUS forced valid); common_block_disable 1; use_io_for_ovc 0.
 *   - LineageOS android_kernel_samsung_exynos9820 a412cfaf (GPL: facts only, no code copied):
 *     phy-exynos-usb3p1.c phy_exynos_usb_v3p1_enable (phy_version 0x301: CLKRST PHY20/PHY30 resets), phy-exynos-usb3p1-reg.h
 *     (same register map as the 990's USBCON), phy-exynos-usbdrd.c utmi_phy_isol (PMU bit 0 = isolation off),
 *     flexpmu_cal_local_exynos9820.h (FSYS0A status bit 0), cmucal-sfr.c (CMU_FSYS0A gates).
 *   - B1L-0375's read-only probe: FSYS0A on, clocks open, Q-channels off (always clocked), DWC_usb31 1.10a in device
 *     mode and halted, CTRL_VER 0x30000, HSP_TEST SIDDQ set (PHY powered down), PMU isolation on.
 * Not written: HSP_TUNE (the board's tune values come from the device DTS, not read: the boot's are kept), the UTMI width
 * and GFLADJ (the boot's are kept). Every write is read back and said.
 */
#include <stdint.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include "redwood_usb_glue.h"

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern void delay(int usec);
#include <pexpert/arm64/b2l_soc.h>
#define PMU_PA                  B2L_SOC_PMU_PA
#define PMU_FSYS0A_STATUS       0x2204u
#define PMU_USBDRD_PHY_CTRL     0x072Cu
#define  PMU_PHY_ENABLE         (1u << 0)
#define CMU_FSYS0A_PA           B2L_SOC_CMU_FSYS0A_PA
#define USBCON_PA               B2L_SOC_USB_PHY_PA
#define DWC3_PA                 B2L_SOC_USB_DWC3_PA
#define DWC3_SIZE               0x10000u

#define CTRL_VER                0x00u
#define LINK_CTRL               0x04u
#define LINK_PORT               0x08u
#define CLKRST                  0x20u
#define PWR                     0x24u
#define COMBO_PMA_CTRL          0x48u
#define UTMI                    0x50u
#define HSP                     0x54u
#define HSP_TUNE                0x58u
#define HSP_TEST                0x5Cu

#define LINKCTRL_PIPE3_FORCE_RX_ELEC_IDLE (1u << 18)
#define LINKCTRL_PIPE3_FORCE_PHY_STATUS   (1u << 17)
#define LINKCTRL_PIPE3_FORCE_EN           (1u << 16)
#define LINKCTRL_DIS_QACT_LINKGATE        (1u << 12)
#define LINKCTRL_DIS_QACT_ID0             (1u << 11)
#define LINKCTRL_DIS_QACT_VBUS_VALID      (1u << 10)
#define LINKCTRL_DIS_QACT_BVALID          (1u << 9)
#define LINKCTRL_FORCE_QACT               (1u << 8)
#define LINKCTRL_BUS_FILTER_BYPASS(x)     (((x) & 0xFu) << 4)
#define LINKPORT_HUB_PORT_SEL_OCD_U3      (1u << 3)
#define LINKPORT_HUB_PORT_SEL_OCD_U2      (1u << 2)
#define CLKRST_PHY20_SW_RST               (1u << 13)
#define CLKRST_PHY20_RST_SEL              (1u << 12)
#define CLKRST_PHY30_SW_RST               (1u << 3)
#define CLKRST_PHY30_RST_SEL              (1u << 2)
#define CLKRST_PORT_RST                   (1u << 1)
#define PMA_LOW_PWRN                      (1u << 4)
#define UTMI_FORCE_VBUSVALID              (1u << 5)
#define UTMI_FORCE_BVALID                 (1u << 4)
#define UTMI_DP_PULLDOWN                  (1u << 3)
#define UTMI_DM_PULLDOWN                  (1u << 2)
#define UTMI_FORCE_SUSPEND                (1u << 1)
#define UTMI_FORCE_SLEEP                  (1u << 0)
#define HSP_VBUSVLDEXTSEL                 (1u << 13)
#define HSP_VBUSVLDEXT                    (1u << 12)
#define HSP_EN_UTMISUSPEND                (1u << 9)
#define HSP_COMMONONN                     (1u << 8)
#define HSP_TEST_SIDDQ                    (1u << 24)
#define HSP_TEST_LINESTATE(x)             (((x) >> 20) & 3u)
#define GUSB3_SUSPHY                      (1u << 17)

static vm_offset_t usbcon, pmu, cmu;
static bool mapped;
static const char *const linestates[4] = { "SE0", "J", "K", "SE1" };

static inline uint32_t rd(vm_offset_t b, uint32_t o) { return *(volatile uint32_t *)(b + o); }
static inline void
wr(vm_offset_t b, uint32_t o, uint32_t v)
{
	*(volatile uint32_t *)(b + o) = v;
	__asm__ volatile ("dsb sy" ::: "memory");
}

static bool
map_all(usb_glue_say_t say)
{
	if (!mapped) {
		pmu = ml_io_map(PMU_PA, 0x3000);
		cmu = ml_io_map(CMU_FSYS0A_PA, 0x4000);
		usbcon = ml_io_map(USBCON_PA, 0x1000);
		if (pmu == 0 || cmu == 0 || usbcon == 0) {
			say("usb: exynos9820: could not map the PMU, CMU or USBCON\n");
			return false;
		}
		mapped = true;
	}
	return true;
}

static void
say_usbcon(usb_glue_say_t say, const char *when)
{
	uint32_t test = rd(usbcon, HSP_TEST);

	say("usb: exynos9820: %s: PMU USBDRD_PHY_CTRL %08x; USBCON VER %08x LINK_CTRL %08x LINK_PORT %08x CLKRST %08x PWR %08x "
	    "PMA %08x\n", when, rd(pmu, PMU_USBDRD_PHY_CTRL), rd(usbcon, CTRL_VER), rd(usbcon, LINK_CTRL), rd(usbcon, LINK_PORT),
	    rd(usbcon, CLKRST), rd(usbcon, PWR), rd(usbcon, COMBO_PMA_CTRL));
	say("usb: exynos9820: %s: UTMI %08x HSP %08x HSP_TUNE %08x HSP_TEST %08x (SIDDQ %u, line %s)\n", when, rd(usbcon, UTMI),
	    rd(usbcon, HSP), rd(usbcon, HSP_TUNE), test, (test & HSP_TEST_SIDDQ) ? 1 : 0, linestates[HSP_TEST_LINESTATE(test)]);
}

/* the power domain and the clocks first (always-on PMU, then CMU_FSYS0A), so that no switched-off block is read */
static bool
e9820_look(usb_glue_say_t say, __unused uint32_t flags)
{
	if (!map_all(say)) {
		return false;
	}
	uint32_t pd = rd(pmu, PMU_FSYS0A_STATUS);
	if (!(pd & 1u)) {
		say("usb: exynos9820: 1: FSYS0A is powered off (status %08x): stopping\n", pd);
		return false;
	}
	uint32_t bus = rd(cmu, 0x2014), early = rd(cmu, 0x2020), apb = rd(cmu, 0x202c);
	/* a gate is shut when MANUAL (bit 20) is set and CG_VALUE (bit 21) clear */
	if (((bus | early | apb) & (1u << 20)) && !((bus & early & apb) & (1u << 21))) {
		say("usb: exynos9820: 1: a USB clock gate is shut (%08x %08x %08x): stopping\n", bus, early, apb);
		return false;
	}
	say_usbcon(say, "1: as the boot left it");
	uint32_t ver = rd(usbcon, CTRL_VER);
	return ver != 0 && ver != 0xffffffffu;
}

static uint32_t
change(usb_glue_say_t say, const char *name, uint32_t off, uint32_t set, uint32_t clear)
{
	uint32_t before = rd(usbcon, off), want = (before & ~clear) | set, after;

	wr(usbcon, off, want);
	after = rd(usbcon, off);
	say("usb: exynos9820: 2: %s %08x -> %08x%s\n", name, before, after, after == want ? "" : " (NOT as written)");
	return after;
}

/* phy_exynos_usb_v3p1_enable's order for USBCON 3.0 with minor >= 1, high speed only */
static int
e9820_phy_on(usb_glue_say_t say, __unused uint32_t flags)
{
	uint32_t ver, v;

	if (!map_all(say)) {
		return ENXIO;
	}
	v = rd(pmu, PMU_USBDRD_PHY_CTRL);
	wr(pmu, PMU_USBDRD_PHY_CTRL, v | PMU_PHY_ENABLE);
	say("usb: exynos9820: 2: PMU USBDRD_PHY_CTRL %08x -> %08x (isolation off)\n", v, rd(pmu, PMU_USBDRD_PHY_CTRL));
	delay(10);
	ver = rd(usbcon, CTRL_VER);
	if (ver == 0 || ver == 0xffffffffu) {
		say("usb: exynos9820: 2: USBCON VER %08x: the PHY's block does not answer, stopping\n", ver);
		return ENXIO;
	}
	/* exynos_cal_usbphy_q_ch(1) */
	change(say, "LINK_CTRL (Q-channel, FORCE_QACT off)", LINK_CTRL, LINKCTRL_DIS_QACT_ID0 | LINKCTRL_DIS_QACT_VBUS_VALID |
	    LINKCTRL_DIS_QACT_BVALID | LINKCTRL_DIS_QACT_LINKGATE, LINKCTRL_FORCE_QACT);
	delay(500);
	change(say, "LINK_CTRL (FORCE_QACT)", LINK_CTRL, LINKCTRL_FORCE_QACT, 0);
	delay(500);
	/* phy_sw_rst_high */
	change(say, "CLKRST (PHY resets asserted)", CLKRST, CLKRST_PHY20_SW_RST | CLKRST_PHY20_RST_SEL | CLKRST_PHY30_SW_RST |
	    CLKRST_PHY30_RST_SEL, 0);
	change(say, "UTMI (out of suspend, no pull-downs)", UTMI, 0, UTMI_FORCE_SUSPEND | UTMI_FORCE_SLEEP | UTMI_DP_PULLDOWN |
	    UTMI_DM_PULLDOWN);
	change(say, "HSP (UTMI suspend, common on)", HSP, HSP_EN_UTMISUSPEND | HSP_COMMONONN, 0);
	delay(100);
	/* link_vbus_filter_en(false), then VBUS and BVALID forced (is_not_vbus_pad) */
	change(say, "LINK_CTRL (bus filter bypass)", LINK_CTRL, LINKCTRL_BUS_FILTER_BYPASS(0xF), 0);
	change(say, "UTMI (VBUS, BVALID forced)", UTMI, UTMI_FORCE_BVALID | UTMI_FORCE_VBUSVALID, 0);
	change(say, "HSP (VBUS valid external)", HSP, HSP_VBUSVLDEXTSEL | HSP_VBUSVLDEXT, 0);
	/* phy_power_en(1) for USBCON 3.0: SIDDQ off */
	change(say, "HSP_TEST (SIDDQ off: powered)", HSP_TEST, 0, HSP_TEST_SIDDQ);
	delay(10);
	/* phy_sw_rst_low */
	change(say, "CLKRST (resets let go)", CLKRST, CLKRST_PHY20_RST_SEL, CLKRST_PHY20_SW_RST | CLKRST_PHY30_SW_RST |
	    CLKRST_PORT_RST);
	delay(75);
	/* phy_exynos_usb_v3p1_pipe_ovrd: no SuperSpeed, PIPE3 held idle, PMA low power */
	change(say, "LINK_CTRL (PIPE3 forced idle)", LINK_CTRL, LINKCTRL_PIPE3_FORCE_EN | LINKCTRL_PIPE3_FORCE_RX_ELEC_IDLE,
	    LINKCTRL_PIPE3_FORCE_PHY_STATUS);
	change(say, "COMBO_PMA_CTRL (low power)", COMBO_PMA_CTRL, PMA_LOW_PWRN, 0);
	/* use_io_for_ovc 0 */
	change(say, "LINK_PORT (OCD selects)", LINK_PORT, LINKPORT_HUB_PORT_SEL_OCD_U3 | LINKPORT_HUB_PORT_SEL_OCD_U2, 0);
	say_usbcon(say, "2: done");
	return 0;
}

static void
e9820_phy_state(char *out, unsigned size)
{
	if (!mapped) {
		snprintf(out, size, "(not mapped)");
		return;
	}
	uint32_t test = rd(usbcon, HSP_TEST), utmi = rd(usbcon, UTMI);

	snprintf(out, size, "line %s, UTMI %08x (VBUSVALID forced %u), SIDDQ %u", linestates[HSP_TEST_LINESTATE(test)], utmi,
	    (utmi & UTMI_FORCE_VBUSVALID) ? 1 : 0, (test & HSP_TEST_SIDDQ) ? 1 : 0);
}

static void
e9820_phy_off(void)
{
	if (!mapped) {
		return;
	}
	wr(usbcon, UTMI, (rd(usbcon, UTMI) & ~(UTMI_FORCE_BVALID | UTMI_FORCE_VBUSVALID)) | UTMI_FORCE_SUSPEND | UTMI_FORCE_SLEEP);
	wr(usbcon, HSP, rd(usbcon, HSP) & ~(HSP_VBUSVLDEXTSEL | HSP_VBUSVLDEXT));
	wr(usbcon, HSP_TEST, rd(usbcon, HSP_TEST) | HSP_TEST_SIDDQ);
	wr(usbcon, CLKRST, rd(usbcon, CLKRST) | CLKRST_PHY20_SW_RST | CLKRST_PHY20_RST_SEL | CLKRST_PHY30_SW_RST |
	    CLKRST_PHY30_RST_SEL);
	wr(pmu, PMU_USBDRD_PHY_CTRL, rd(pmu, PMU_USBDRD_PHY_CTRL) & ~PMU_PHY_ENABLE);
}

static const struct redwood_usb_glue exynos9820_glue = {
	.name = "exynos9820",
	.dwc3_pa = DWC3_PA,
	.dwc3_size = DWC3_SIZE,
	.look = e9820_look,
	.phy_on = e9820_phy_on,
	.phy_state = e9820_phy_state,
	.phy_off = e9820_phy_off,
	.gusb2_set = 0, .gusb2_clear = 0,      /* the boot's 8-bit UTMI, USBTRDTIM 9 (0375) */
	.gfladj_mask = 0, .gfladj_value = 0,
	.gusb3_set = GUSB3_SUSPHY,
	.keep_guctl = true,
};

const struct redwood_usb_glue *redwood_usb_glue_exynos9820(void);
const struct redwood_usb_glue *
redwood_usb_glue_exynos9820(void)
{
	return &exynos9820_glue;
}
