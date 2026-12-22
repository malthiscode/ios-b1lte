/*
 * The Galaxy S10's (beyond1lte) flashlight, for Darwin: /dev/hakios-torch, the node of board/torch.c (a level of 0 to 1000,
 * a 32-bit number, 0 dark; a read gives what is lit), which components/camera/src/inject_capture.c gives iOS's flashlight
 * server in cameracaptured.
 *
 * Ported from the old iOS port (beyond2lte-ios-refactor, drivers/battery/B2LBattery.h, B1L-0356..0520), where Control
 * Center's button lit the LED on the phone: LED 1 of the S2MPB02 (0x59 on gpp6-0/1), by FLED_CTRL1 0x12 (bits 7:6: 11 torch
 * on, 00 off) and FLED_CUR1 0x14 (bits 3:0: the torch's current, 20 mA a step from 1 -- Samsung's leds-s2mpb02.c/.h, read as
 * data). Darwin's levels are 40 to 100 mA, 100 mA the most, as Android's own flashlight. No time limit, as there (the
 * owner's choice). Only those two registers are written, each read back; on any doubt both are put back as found at boot.
 *
 * Boot-arg:
 *   s10_torch=1    on (default off: nothing read or written). The loader's torch=3 goes with it: the loader then says that
 *                  the camera has a flash, without which Control Center has no flashlight (board/torch.c itself does
 *                  nothing here: this board has no "torch-pm8350c").
 */
#include <libkern/libkern.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <sys/conf.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include "kernel.h"
#include "board.h"
#include "log.h"
#include "s10_i2c.h"

static LCK_GRP_DECLARE(s10_torch_group, "s10-torch");
LCK_MTX_DECLARE(hakios_s10_pb02_lock, &s10_torch_group);

#define PB02            0x59
#define FLED_CTRL1      0x12
#define FLED_CUR1       0x14

static struct s10_i2c bus = { .off = { 0x40, 0x40 }, .pin = { 0, 1 } };         /* gpp6-0/1 */
static uint8_t found_ctrl, found_cur;
static uint32_t lit;                    /* the level, 0 dark */
static unsigned said;

static bool
put(uint8_t reg, uint8_t value)
{
	uint8_t back = 0;
	int e = s10_i2c_put_checked(&bus, PB02, reg, value, &back);

	if (e == S10_I2C_OK && back == value) {
		return true;
	}
	hakios_say("s10_torch: register %02x: %02x written, %02x read (%s)\n", reg, value, back, s10_i2c_error(e));
	return false;
}

static bool
dark(void)
{
	bool off = false;

	for (unsigned i = 0; i < 3 && !off; i++) {
		off = put(FLED_CTRL1, found_ctrl);
	}
	(void)put(FLED_CUR1, found_cur);
	return off;
}

static int
s10_torch_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	uint32_t level, step;
	int error;

	if (uio_resid(uio) < (user_ssize_t)sizeof(level)) {
		return EINVAL;
	}
	if ((error = uiomove((caddr_t)&level, sizeof(level), uio)) != 0) {
		return error;
	}
	level = level > 1000 ? 1000 : level;
	step = MAX(2u, 1 + level * 4 / 1000);                   /* 40 to 100 mA */
	lck_mtx_lock(&hakios_s10_pb02_lock);
	if (level != 0 && put(FLED_CUR1, (uint8_t)((found_cur & 0xf0) | step)) &&
	    (lit != 0 || put(FLED_CTRL1, (uint8_t)(found_ctrl | 0xc0)))) {
		lit = level;
	} else {
		bool off = (level == 0 && lit == 0) || dark();

		error = level != 0 || !off ? EIO : 0;
		lit = off ? 0 : 1000;                           /* (not seen off: to be put out again when asked) */
	}
	if (said < 40) {
		said++;
		hakios_say("s10_torch: level %u of 1000 asked: %s%s\n", level, lit != 0 ? "lit" : "dark", error != 0 ? ", NOT AS ASKED" : "");
	}
	lck_mtx_unlock(&hakios_s10_pb02_lock);
	return error;
}

static int
s10_torch_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	uint32_t level = lit;

	if (uio_offset(uio) != 0) {
		return 0;
	}
	return uiomove((caddr_t)&level, (int)MIN(sizeof(level), (size_t)uio_resid(uio)), uio);
}

static int
s10_torch_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	return 0;
}

static const struct cdevsw s10_torch_cdevsw = {
	.d_open = s10_torch_open, .d_close = s10_torch_open, .d_read = s10_torch_read, .d_write = s10_torch_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

void hakios_s10_torch_init(void);
void
hakios_s10_torch_init(void)
{
	const struct hakios_board *b = hakios_board();
	uint8_t reg = 0, id = 0;
	uint32_t on = 0;
	int e, major;

	if (!PE_parse_boot_argn("s10_torch", &on, sizeof(on)) || on == 0 || b == NULL || b->name == NULL ||
	    strcmp(b->name, "beyond1lte") != 0) {
		return;
	}
	if ((bus.pins = s10_peric1_pins()) == NULL) {
		hakios_say("s10_torch: the PERIC1 pins' clocks are off: no flashlight\n");
		return;
	}
	lck_mtx_lock(&hakios_s10_pb02_lock);
	e = s10_i2c_transfer(&bus, PB02, &reg, 1, &id, 1);
	reg = FLED_CTRL1;
	e = e != S10_I2C_OK ? e : s10_i2c_transfer(&bus, PB02, &reg, 1, &found_ctrl, 1);
	reg = FLED_CUR1;
	e = e != S10_I2C_OK ? e : s10_i2c_transfer(&bus, PB02, &reg, 1, &found_cur, 1);
	lck_mtx_unlock(&hakios_s10_pb02_lock);
	if (e != S10_I2C_OK || (found_ctrl & 0xc0) != 0) {
		hakios_say("s10_torch: S2MPB02 %s, FLED_CTRL1 %02x%s: no flashlight\n", s10_i2c_error(e), found_ctrl,
		    (found_ctrl & 0xc0) != 0 ? " (already lit)" : "");
		return;
	}
	major = cdevsw_add(-1, &s10_torch_cdevsw);
	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-torch") == NULL) {
		hakios_say("s10_torch: /dev/hakios-torch cannot be made\n");
		return;
	}
	hakios_say("s10_torch: ready: S2MPB02 id %02x, FLED_CTRL1 %02x FLED_CUR1 %02x (/dev/hakios-torch)\n", id, found_ctrl, found_cur);
}
