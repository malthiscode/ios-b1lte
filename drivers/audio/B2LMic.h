/* SPDX-License-Identifier: BSD-2-Clause
 * B2L microphone, step by step (B1L-0496). The S10's microphones go through the Cirrus CS47L93 codec, wired as on the
 * S9 of Scion-Project/hackios-xnu-kernel (drivers/audio/codec/hakios.cs47l93.c): DMIC1 on IN3L, MICBIAS1A, AIF1 to
 * ABOX's UAIF0. Facts, each from Samsung's exynos9820 kernel (LineageOS android_kernel_samsung_exynos9820) or the
 * board's device tree (ref-dts/exynos9820-beyond1lte_eur_open_26.dts):
 *   - codec on spi@10470000 (SPI2). Pins (exynos9820.dts spi2-bus, board spi2-cs-func): gpp0-4..6 function 2, CS gpp0-7.
 *     Which of 4..6 is clock, out and in: INFERRED from the USI order (RXD_SPICLK, TXD_SPIDO, RTSn_SPIDI, CTSn_SPICS).
 *   - gpp0 and gpg1 are banks 0x000 and 0x0A0 of PERIC0's pin controller (pinctrl-exynos-arm64.c, banks5).
 *   - reset gpg1-0, released high (reset-gpios flags 0; madera-core.c sets it to 1 to release).
 *   - DCVDD and CPVDD2: LDO18M of the S2MPS19, "vdd_codec_1p2", 1.2 V, not always on. L18CTRL 0x57 in the PMIC block,
 *     enable [7:6] = 3, voltage [5:0] in range 3 (700 mV + 12.5 mV a step: 1.2 V is 40) (s2mps19-regulator.h/.c).
 *   - SPI register format (cs47l92-tables.c cs47l92_16bit_spi_regmap): 32-bit address, big endian, read flag in its top
 *     bit (regmap's default for SPI), 16 bits of padding, 16-bit value. Register 0 is the ID, 0x6371 for the
 *     CS47L92/93 (madera-core.c).
 *
 * Boot-arg b2l_mic=N (default 2):
 *   0  nothing.
 *   1  reads only: the pins, the reset and LDO18M as S-Boot leaves them.
 *   2  LDO18M on if it is off, the pins to GPIO, the reset released, register 0 read over SPI. Then every write is
 *      undone in reverse order: reset held, pins and LDO18M as they were found.
 * The steps after this one (FLL, MICBIAS, IN3L, AIF1, UAIF0 and WDMA1, /dev/hakios-mic) come once the ID answers.
 */
#ifndef B2L_MIC_H
#define B2L_MIC_H

extern "C" int b2l_pmic_rw(uint32_t type, uint32_t reg, uint32_t func, uint8_t *v);

#define B2L_MIC_GPP0        0x000u
#define B2L_MIC_GPG1        0x0a0u
#define B2L_MIC_CLK         4u
#define B2L_MIC_MOSI        5u
#define B2L_MIC_MISO        6u
#define B2L_MIC_CS          7u
#define B2L_MIC_PMIC_TYPE   1u
#define B2L_MIC_L18CTRL     0x57u
#define B2L_MIC_L18_ON      0xc0u
#define B2L_MIC_L18_1V2     40u
#define B2L_MIC_ID          0x6371u

struct b2l_mic_spi { volatile uint8_t *p0; uint32_t dat; };

static void b2l_mic_pin(struct b2l_mic_spi *s, unsigned pin, bool high)
{
    s->dat = high ? s->dat | (1u << pin) : s->dat & ~(1u << pin);
    b2l_aud_wr(s->p0, B2L_MIC_GPP0 + 4, s->dat);
    IODelay(1);
}

/* SPI mode 0, most significant bit first: out on the falling edge, in on the rising one */
static uint8_t b2l_mic_byte(struct b2l_mic_spi *s, uint8_t out)
{
    uint8_t in = 0;
    for (int b = 7; b >= 0; b--) {
        b2l_mic_pin(s, B2L_MIC_MOSI, (out >> b) & 1);
        b2l_mic_pin(s, B2L_MIC_CLK, true);
        in = (uint8_t)(in << 1 | ((b2l_aud_rd(s->p0, B2L_MIC_GPP0 + 4) >> B2L_MIC_MISO) & 1));
        b2l_mic_pin(s, B2L_MIC_CLK, false);
    }
    return in;
}

static uint16_t b2l_mic_read(struct b2l_mic_spi *s, uint32_t reg)
{
    uint32_t a = reg | 0x80000000u;
    b2l_mic_pin(s, B2L_MIC_CS, false);
    for (int i = 3; i >= 0; i--) b2l_mic_byte(s, (uint8_t)(a >> (8 * i)));
    b2l_mic_byte(s, 0); b2l_mic_byte(s, 0);
    uint16_t v = (uint16_t)(b2l_mic_byte(s, 0) << 8);
    v |= b2l_mic_byte(s, 0);
    b2l_mic_pin(s, B2L_MIC_CS, true);
    return v;
}

static void b2l_mic_probe(void)
{
    uint32_t level = 2;
    PE_parse_boot_argn("b2l_mic", &level, sizeof(level));
    if (!level) { b2l_diag_record("B2L MIC: off (b2l_mic=0)\n"); return; }
    volatile uint8_t *p0 = (volatile uint8_t *)ml_io_map(B2L_AUD_PERIC0_PIN_PA, 0x1000);
    if (!p0) { b2l_diag_record("B2L MIC: map failed\n"); return; }

    uint32_t con = b2l_aud_rd(p0, B2L_MIC_GPP0), dat = b2l_aud_rd(p0, B2L_MIC_GPP0 + 4);
    uint32_t pud = b2l_aud_rd(p0, B2L_MIC_GPP0 + 8);
    uint32_t rcon = b2l_aud_rd(p0, B2L_MIC_GPG1), rdat = b2l_aud_rd(p0, B2L_MIC_GPG1 + 4);
    uint8_t l18 = 0;
    int pe = b2l_pmic_rw(B2L_MIC_PMIC_TYPE, B2L_MIC_L18CTRL, 0, &l18);
    b2l_diag_record("B2L MIC: 1: gpp0 con=%08x dat=%02x pud=%08x (spi fn %u%u%u%u) gpg1 con=%08x dat=%02x (reset fn %u, %s) "
        "L18CTRL=%02x err=%d (%s, vsel %u)\n", con, dat & 0xff, pud,
        b2l_aud_pin_fn(con, 4), b2l_aud_pin_fn(con, 5), b2l_aud_pin_fn(con, 6), b2l_aud_pin_fn(con, 7),
        rcon, rdat & 0xff, b2l_aud_pin_fn(rcon, 0), (rdat & 1) ? "released" : "held",
        l18, pe, (l18 & B2L_MIC_L18_ON) == B2L_MIC_L18_ON ? "on" : "off", l18 & 0x3f);
    if (level < 2 || pe) return;

    /* 2: the supply, the pins, the reset, the ID */
    bool l18_set = false;
    if ((l18 & B2L_MIC_L18_ON) != B2L_MIC_L18_ON) {
        uint8_t v = B2L_MIC_L18_ON | B2L_MIC_L18_1V2, back = 0;
        if (b2l_pmic_rw(B2L_MIC_PMIC_TYPE, B2L_MIC_L18CTRL, 1, &v) || b2l_pmic_rw(B2L_MIC_PMIC_TYPE, B2L_MIC_L18CTRL, 0, &back) ||
            back != v) {
            b2l_diag_record("B2L MIC: 2: LDO18M on failed (read back %02x)\n", back);
            v = l18; (void)b2l_pmic_rw(B2L_MIC_PMIC_TYPE, B2L_MIC_L18CTRL, 1, &v);
            return;
        }
        l18_set = true;
        IOSleep(5);   /* regulator-enable-ramp-delay 5000 us */
    }
    struct b2l_mic_spi s = { p0, dat | (1u << B2L_MIC_CS) };
    b2l_aud_wr(p0, B2L_MIC_GPP0 + 4, s.dat & ~(1u << B2L_MIC_CLK));
    s.dat &= ~(1u << B2L_MIC_CLK);
    uint32_t c = con & ~(0xfu << 16 | 0xfu << 20 | 0xfu << 24 | 0xfu << 28);
    b2l_aud_wr(p0, B2L_MIC_GPP0, c | 1u << 16 | 1u << 20 | 1u << 28);   /* clock, out, CS: outputs; in: input */
    b2l_aud_wr(p0, B2L_MIC_GPG1, (rcon & ~0xfu) | 1u);
    b2l_aud_wr(p0, B2L_MIC_GPG1 + 4, rdat & ~1u);
    IOSleep(2);
    b2l_aud_wr(p0, B2L_MIC_GPG1 + 4, rdat | 1u);
    IOSleep(10);   /* madera-core.c: boot done within a few ms of the reset's release */
    uint16_t id = b2l_mic_read(&s, 0), rev = b2l_mic_read(&s, 1);
    b2l_diag_record("B2L MIC: 2: codec register 0 = %04x (%s), 1 = %04x%s\n", id,
        id == B2L_MIC_ID ? "CS47L92/93, answers" : "NOT the expected 6371", rev, l18_set ? ", LDO18M turned on" : "");

    /* undo, in reverse */
    b2l_aud_wr(p0, B2L_MIC_GPG1 + 4, rdat);
    b2l_aud_wr(p0, B2L_MIC_GPG1, rcon);
    b2l_aud_wr(p0, B2L_MIC_GPP0, con);
    b2l_aud_wr(p0, B2L_MIC_GPP0 + 4, dat);
    if (l18_set) { uint8_t v = l18; (void)b2l_pmic_rw(B2L_MIC_PMIC_TYPE, B2L_MIC_L18CTRL, 1, &v); }
    b2l_diag_record("B2L MIC: 2: undone (pins, reset%s as found)\n", l18_set ? ", LDO18M" : "");
}
#endif
