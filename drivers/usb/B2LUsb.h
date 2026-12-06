/* SPDX-License-Identifier: BSD-2-Clause
 * B1L-0374, USB step 1: READ-ONLY probe of what S-Boot leaves of the USB device side, nothing written.
 * Order, so that no switched-off block is ever read (a read there can hang the bus):
 *   1. PMU (always on): power domain FSYS0A (0x15862200: config, status bit0 = on, flexpmu_cal_local_exynos9820.h fsys0a_status) and USBDRD_PHY_CTRL (0x1586072C);
 *   2. only if FSYS0A is on: CMU_FSYS0A (0x10A00000) USB31DRD clock gates and Q-channels;
 *   3. only if the bus clock gate and the link Q-channel are open: DWC3 globals and device registers
 *      (0x10C00000 + 0xC100..) and the PHY control block (0x10B00000).
 * Facts from the S10's DTS (usb@10C00000 dwc3, phy@10B00000 { 0x10b00000 0x200, 0x10ae0000, 0x10af0000 },
 * pd-fsys0a@15862200, pmu_offset 0x72c) and LineageOS android_kernel_samsung_exynos9820 a412cfaf
 * cal-if/exynos9820/cmucal-sfr.c (GPL: facts only, no code copied); DWC3 register offsets from the Synopsys
 * databook as Linux core.h names them. Kill switch: b2l_usb=0.
 */
#ifndef B2L_USB_H
#define B2L_USB_H
#include <pexpert/arm64/b2l_soc.h>
#define B2L_USB_PMU_PA        B2L_SOC_PMU_PA
#define B2L_USB_PD_FSYS0A     0x2200u        /* +0 config, +4 status (bit0: on); B1L-0375: 0374 wrongly wanted 0xF */
#define B2L_USB_PHY_CTRL      0x072Cu
#define B2L_USB_CMU_PA        B2L_SOC_CMU_FSYS0A_PA
#define B2L_USB_DWC3_PA       B2L_SOC_USB_DWC3_PA
#define B2L_USB_PHY_PA        B2L_SOC_USB_PHY_PA

static void b2l_usb_probe(void)
{
    uint32_t on = 1;
    PE_parse_boot_argn("b2l_usb", &on, sizeof(on));
    if (!on) { b2l_diag_record("B2L USB: off (b2l_usb=0)\n"); return; }
    volatile uint8_t *pmu = (volatile uint8_t *)ml_io_map(B2L_USB_PMU_PA, 0x3000);
    if (!pmu) return;
    uint32_t pdc = b2l_batt_rd(pmu, B2L_USB_PD_FSYS0A), pds = b2l_batt_rd(pmu, B2L_USB_PD_FSYS0A + 4);
    b2l_diag_record("B2L USB: pd fsys0a config %x status %x | pmu usbdrd_phy_ctrl %x\n", pdc, pds,
        b2l_batt_rd(pmu, B2L_USB_PHY_CTRL));
    if (!(pds & 1)) { b2l_diag_record("B2L USB: FSYS0A powered off: nothing more read\n"); return; }
    volatile uint8_t *cmu = (volatile uint8_t *)ml_io_map(B2L_USB_CMU_PA, 0x4000);
    if (!cmu) return;
    static const uint16_t gates[] = { 0x2008, 0x200c, 0x2010, 0x2014, 0x2018, 0x201c, 0x2020, 0x2024, 0x2028, 0x202c, 0x2030 };
    static const uint16_t qchs[] = { 0x3000, 0x3020, 0x3028, 0x302c, 0x3030 };
    uint32_t g[11], q[5];
    for (unsigned i = 0; i < 11; i++) g[i] = b2l_batt_rd(cmu, gates[i]);
    for (unsigned i = 0; i < 5; i++) q[i] = b2l_batt_rd(cmu, qchs[i]);
    b2l_diag_record("B2L USB: cmu gates 2008..2030 %x %x %x %x %x %x %x %x %x %x %x | qch ref %x apb %x pcs %x ctrl %x link %x\n",
        g[0], g[1], g[2], g[3], g[4], g[5], g[6], g[7], g[8], g[9], g[10], q[0], q[1], q[2], q[3], q[4]);
    /* ACLK_BUS (0x2014), BUS_CLK_EARLY (0x2020), APB pclk of the PHY (0x202c); Q-channels of the link and APB */
    bool open = b2l_aud_gate_open(g[3]) && b2l_aud_gate_open(g[6]) && b2l_aud_gate_open(g[9]) &&
        b2l_aud_qch_open(q[1]) && b2l_aud_qch_open(q[4]);
    if (!open) { b2l_diag_record("B2L USB: a USB clock is gated: DWC3 and PHY not read\n"); return; }
    volatile uint8_t *d = (volatile uint8_t *)ml_io_map(B2L_USB_DWC3_PA, 0x10000);
    volatile uint8_t *phy = (volatile uint8_t *)ml_io_map(B2L_USB_PHY_PA, 0x1000);
    if (!d || !phy) return;
    b2l_diag_record("B2L USB: dwc3 gsnpsid %x gctl %x gsts %x gusb2phycfg %x gusb3pipectl %x gevnt %x:%x size %x count %x\n",
        b2l_batt_rd(d, 0xc120), b2l_batt_rd(d, 0xc110), b2l_batt_rd(d, 0xc118), b2l_batt_rd(d, 0xc200),
        b2l_batt_rd(d, 0xc2c0), b2l_batt_rd(d, 0xc404), b2l_batt_rd(d, 0xc400), b2l_batt_rd(d, 0xc408), b2l_batt_rd(d, 0xc40c));
    b2l_diag_record("B2L USB: dwc3 dcfg %x dctl %x devten %x dsts %x dalepena %x ghwparams0..3 %x %x %x %x\n",
        b2l_batt_rd(d, 0xc700), b2l_batt_rd(d, 0xc704), b2l_batt_rd(d, 0xc708), b2l_batt_rd(d, 0xc70c),
        b2l_batt_rd(d, 0xc720), b2l_batt_rd(d, 0xc140), b2l_batt_rd(d, 0xc144), b2l_batt_rd(d, 0xc148), b2l_batt_rd(d, 0xc14c));
    for (unsigned o = 0; o < 0x80; o += 0x20)
        b2l_diag_record("B2L USB: phy +%02x %x %x %x %x %x %x %x %x\n", o, b2l_batt_rd(phy, o), b2l_batt_rd(phy, o + 4),
            b2l_batt_rd(phy, o + 8), b2l_batt_rd(phy, o + 12), b2l_batt_rd(phy, o + 16), b2l_batt_rd(phy, o + 20),
            b2l_batt_rd(phy, o + 24), b2l_batt_rd(phy, o + 28));
}
#endif
