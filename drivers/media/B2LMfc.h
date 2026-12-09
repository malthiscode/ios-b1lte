/* SPDX-License-Identifier: BSD-2-Clause
 * B2L hardware video decoder, first step (B1L-0496): what S-Boot leaves of the Exynos 9820's MFC.
 * Facts from Samsung's exynos9820.dts and drivers/media/platform/exynos/mfc (LineageOS android_kernel_samsung_exynos9820):
 * MFC at 0x188D0000 (0x10000), ip_ver 0x1300, IRQ 0x152, in pd-mfc (PMU 0x15862600, CONFIGURATION +0, STATUS +4);
 * MFC_REG_FW_VERSION 0xF000, MFC_REG_MFC_VERSION 0xF028, MFC_REG_RISC_ON 0x0000.
 * Scion-Project/hackios-xnu-kernel has a driver for the S9's MFC (drivers/media/mfc/hakios.exynos_mfc.c) and a bridge to
 * VideoToolbox (userland/src/mfc_vt.m); the 9820's is a newer version, so its register use must be checked first.
 *
 * Boot-arg b2l_mfc=N (default 1): 0 nothing; 1 the power domain alone (never the block: an unclocked read may hang the
 * bus); 2 also MFC's version registers, only if the domain is on. Nothing is ever written.
 */
#ifndef B2L_MFC_H
#define B2L_MFC_H

#define B2L_MFC_PA        0x188d0000ULL
#define B2L_MFC_PD_PA     0x15862000ULL   /* page of pd-mfc */
#define B2L_MFC_PD_OFF    0x600u

static void b2l_mfc_probe(void)
{
    uint32_t level = 1;
    PE_parse_boot_argn("b2l_mfc", &level, sizeof(level));
    if (!level) return;
    volatile uint8_t *pd = (volatile uint8_t *)ml_io_map(B2L_MFC_PD_PA, 0x1000);
    if (!pd) { b2l_diag_record("B2L MFC: map failed\n"); return; }
    uint32_t conf = *(volatile uint32_t *)(pd + B2L_MFC_PD_OFF), st = *(volatile uint32_t *)(pd + B2L_MFC_PD_OFF + 4);
    bool on = (st & 0xf) == 0xf;
    b2l_diag_record("B2L MFC: pd-mfc conf=%08x status=%08x (%s)\n", conf, st, on ? "on" : "off");
    if (level < 2 || !on) return;
    volatile uint8_t *m = (volatile uint8_t *)ml_io_map(B2L_MFC_PA, 0x10000);
    if (!m) return;
    b2l_diag_record("B2L MFC: version=%08x fw=%08x risc_on=%08x\n", *(volatile uint32_t *)(m + 0xf028),
        *(volatile uint32_t *)(m + 0xf000), *(volatile uint32_t *)(m + 0x0000));
}
#endif
