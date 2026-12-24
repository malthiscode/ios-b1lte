/* SPDX-License-Identifier: BSD-2-Clause
 * B1L-0378: what the USB console (redwood_dwc3.c) needs of the rest of the S10 port, so that the phone can be worked on
 * from the Mac alone (b1l-tools/b2l-usb.py):
 *   - the picture the display is scanning out now (B2LFramebuffer.cpp, b2l_fb_scanout) for "shot";
 *   - touches and buttons given to iOS as the touch screen's and the keys' are (B2LHID.cpp, b2l_hid_touch/b2l_hid_key);
 *   - files, by absolute path, as root: ls, stat, mkdir, rm (a file or an empty directory), mv, and the open/read/write
 *     helpers of "get" and "put";
 *   - requests to the agent in SpringBoard (userspace/b2l-springboard.m, v9): "sb launch ID", "sb open URL", "sb apps"
 *     through the sysctl kern.redwood.usb_sb (it answers on its standard error,
 *     which comes here as "U SpringBoard| sb: ...");
 *   - lsreset [sb]: lsd's LaunchServices stores set aside (as B1L-0340 does at boot), lsd stopped (and SpringBoard with
 *     "sb"), so that /Applications is read again;
 *   - reboot [recovery] (B1L-0380: the PMU reset, PE_halt_restart).
 * Answers are log lines "usb: ..." (printf: the kernel's log goes to the host).
 */
#include <stdbool.h>
#include <stdint.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/dirent.h>
#include <sys/proc.h>
#include <sys/reboot.h>
#include <sys/sysctl.h>
#include <sys/uio.h>
#include <sys/vnode.h>
#include <sys/mount.h>
#include <sys/time.h>
#include <sys/kauth.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <libkern/crc.h>
#include <os/atomic_private.h>
#include <mach/mach_types.h>
#include "redwood_input.h"
#include <pexpert/pexpert.h>
#include <kern/clock.h>                /* delay */
#include <IOKit/IOPlatformExpert.h>   /* PE_halt_restart, kPERestartCPU */

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern void IOSleep(unsigned milliseconds);
extern int b2l_fb_scanout(uint64_t *pa, uint32_t *bytes_per_row);
extern int hakios_kernel_rename(const char *from, const char *to, int replace, vfs_context_t ctx);
extern int hakios_kernel_unlink(const char *path, vfs_context_t ctx);
extern int hakios_kernel_rmdir(const char *path, vfs_context_t ctx);
extern int hakios_kernel_mkdir(const char *path, int mode, vfs_context_t ctx);
extern kern_return_t kernel_thread_start(thread_continue_t continuation, void *parameter, thread_t *new_thread);
extern void thread_deallocate(thread_t thread);

#define SAY(...) printf("usb: " __VA_ARGS__)

/* ---- the screen ---- */

/* the buffer the display reads now (zero-copy: one of backboardd's surfaces), mapped once per address */
int redwood_fb_scanned(uintptr_t *base, uint32_t *width, uint32_t *height, uint32_t *rowbytes, unsigned *index);
int
redwood_fb_scanned(uintptr_t *base, __unused uint32_t *width, uint32_t *height, uint32_t *rowbytes, unsigned *index)
{
	static struct { uint64_t pa; uintptr_t va; vm_size_t size; } maps[6];
	uint64_t pa = 0;
	uint32_t bpr = 0;

	if (!b2l_fb_scanout(&pa, &bpr) || pa == 0 || bpr < *width * 4 || bpr > 16384) {
		return 0;               /* the boot framebuffer, as before */
	}
	vm_size_t size = round_page((vm_size_t)bpr * *height);
	unsigned i;
	for (i = 0; i < 6 && maps[i].pa != 0 && (maps[i].pa != pa || maps[i].size != size); i++) {
	}
	if (i == 6) {
		SAY("shot: a 7th buffer address %#llx: not mapped\n", pa);
		return 0;
	}
	if (maps[i].pa == 0) {
		maps[i].va = (uintptr_t)ml_io_map((vm_offset_t)pa, size);
		if (maps[i].va == 0) {
			return 0;
		}
		maps[i].pa = pa;
		maps[i].size = size;
	}
	*base = maps[i].va;
	*rowbytes = bpr;
	*index = i;
	return 1;
}

/* ---- touches and buttons ---- */

/* x, y: 0..65535 across the display (redwood_input.h); B2LHID takes 0..4095 */
/* HakiOS port: the touch screen's own way in (board/input.c), same 0..65535 coordinates and event kinds */
extern void hakios_touch_post(uint32_t type, uint32_t finger, uint32_t x, uint32_t y);
void redwood_touch_post(uint32_t type, uint32_t finger, uint32_t x, uint32_t y);
void
redwood_touch_post(uint32_t type, uint32_t finger, uint32_t x, uint32_t y)
{
	hakios_touch_post(type, finger, x, y);
}

static struct {
	uint32_t x0, y0, x1, y1, ms;    /* 0..65535; ms: how long the finger stays (a tap: 60) */
	int button;                     /* REDWOOD_BUTTON_*, 0: a touch */
} gesture;
static volatile uint32_t gesture_busy;
#define BUTTON_SHOT 100         /* power and volume up together: iOS's screenshot */

static void
gesture_thread(__unused void *arg, __unused wait_result_t wr)
{
	if (gesture.button == BUTTON_SHOT) {
		redwood_touch_post(REDWOOD_BUTTON_DOWN, REDWOOD_BUTTON_LOCK, 0, 0);
		redwood_touch_post(REDWOOD_BUTTON_DOWN, REDWOOD_BUTTON_VOLUME_UP, 0, 0);
		IOSleep(gesture.ms);
		redwood_touch_post(REDWOOD_BUTTON_UP, REDWOOD_BUTTON_VOLUME_UP, 0, 0);
		redwood_touch_post(REDWOOD_BUTTON_UP, REDWOOD_BUTTON_LOCK, 0, 0);
	} else if (gesture.button != 0) {
		redwood_touch_post(REDWOOD_BUTTON_DOWN, (uint32_t)gesture.button, 0, 0);
		IOSleep(gesture.ms);
		redwood_touch_post(REDWOOD_BUTTON_UP, (uint32_t)gesture.button, 0, 0);
	} else {
		uint32_t steps = gesture.ms / 8;

		redwood_touch_post(REDWOOD_TOUCH_DOWN, 0, gesture.x0, gesture.y0);
		for (uint32_t i = 1; i <= steps; i++) {
			IOSleep(8);
			redwood_touch_post(REDWOOD_TOUCH_MOVE, 0, gesture.x0 + (uint32_t)(((int64_t)gesture.x1 - gesture.x0) * i / steps),
			    gesture.y0 + (uint32_t)(((int64_t)gesture.y1 - gesture.y0) * i / steps));
		}
		if (steps == 0) {
			IOSleep(gesture.ms);
		}
		redwood_touch_post(REDWOOD_TOUCH_UP, 0, gesture.x1, gesture.y1);
	}
	os_atomic_store(&gesture_busy, 0, release);
}

static void
gesture_start(void)
{
	thread_t t;

	if (kernel_thread_start(gesture_thread, NULL, &t) != KERN_SUCCESS) {
		os_atomic_store(&gesture_busy, 0, release);
		SAY("touch: no thread\n");
		return;
	}
	thread_deallocate(t);
}

static bool
numbers(const char *s, uint32_t *v, unsigned most, unsigned *got)
{
	*got = 0;
	while (*s) {
		while (*s == ' ') {
			s++;
		}
		if (*s == 0) {
			break;
		}
		if (*s < '0' || *s > '9' || *got == most) {
			return false;
		}
		uint32_t n = 0;
		for (; *s >= '0' && *s <= '9'; s++) {
			n = n * 10 + (uint32_t)(*s - '0');
			if (n > 100000) {
				return false;
			}
		}
		v[(*got)++] = n;
	}
	return true;
}

/* "touch X Y [X2 Y2 [MS]]": thousandths of the screen's width and height; a tap, or a swipe (or a long press: X2 Y2 = X Y) */
void redwood_input_console_touch(const char *arg);
void
redwood_input_console_touch(const char *arg)
{
	uint32_t v[5];
	unsigned n;

	if (!numbers(arg, v, 5, &n) || (n != 2 && n != 4 && n != 5) || v[0] > 1000 || v[1] > 1000 ||
	    (n >= 4 && (v[2] > 1000 || v[3] > 1000)) || (n == 5 && v[4] > 10000)) {
		SAY("touch X Y [X2 Y2 [MS]]: X, Y in thousandths (0-1000), MS up to 10000\n");
		return;
	}
	if (!os_atomic_cmpxchg(&gesture_busy, 0, 1, acquire)) {
		SAY("touch: one is still going on\n");
		return;
	}
	gesture.button = 0;
	gesture.x0 = v[0] * 65535 / 1000;
	gesture.y0 = v[1] * 65535 / 1000;
	gesture.x1 = n >= 4 ? v[2] * 65535 / 1000 : gesture.x0;
	gesture.y1 = n >= 4 ? v[3] * 65535 / 1000 : gesture.y0;
	gesture.ms = n == 5 ? v[4] : n == 4 ? 300 : 60;
	SAY("touch %u,%u -> %u,%u in %u ms\n", v[0], v[1], n >= 4 ? v[2] : v[0], n >= 4 ? v[3] : v[1], gesture.ms);
	gesture_start();
}

/* "button lock|home|up|down [MS]" (100 ms by default) */
void redwood_input_console_button(const char *arg);
void
redwood_input_console_button(const char *arg)
{
	static const struct { const char *name; int button; } names[] = {
		{ "lock", REDWOOD_BUTTON_LOCK }, { "power", REDWOOD_BUTTON_LOCK }, { "home", REDWOOD_BUTTON_HOME },
		{ "up", REDWOOD_BUTTON_VOLUME_UP }, { "down", REDWOOD_BUTTON_VOLUME_DOWN },
		{ "shot", BUTTON_SHOT },
	};
	char name[16];
	size_t l = 0;
	uint32_t ms = 100;
	unsigned n;

	while (arg[l] && arg[l] != ' ' && l < sizeof(name) - 1) {
		name[l] = arg[l];
		l++;
	}
	name[l] = 0;
	if (arg[l] == ' ' && (!numbers(arg + l, &ms, 1, &n) || ms > 10000)) {
		ms = 0;
	}
	int button = 0;
	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (strcmp(name, names[i].name) == 0) {
			button = names[i].button;
		}
	}
	if (button == 0 || ms == 0) {
		SAY("button lock|home|up|down|shot [MS]\n");
		return;
	}
	if (!os_atomic_cmpxchg(&gesture_busy, 0, 1, acquire)) {
		SAY("button: a touch is still going on\n");
		return;
	}
	gesture.button = button;
	gesture.ms = ms;
	SAY("button %s for %u ms\n", name, ms);
	gesture_start();
}

/* ---- files ---- */

/* absolute, no "..", no "//" */
static bool
path_ok(const char *p)
{
	size_t l = strnlen(p, MAXPATHLEN);

	if (l == 0 || l >= MAXPATHLEN || p[0] != '/') {
		return false;
	}
	for (size_t i = 0; i < l; i++) {
		if (p[i] == '/' && (p[i + 1] == '/' || (p[i + 1] == '.' && p[i + 2] == '.' && (p[i + 3] == '/' || p[i + 3] == 0)))) {
			return false;
		}
	}
	return true;
}

static const char *
type_of(enum vtype t)
{
	return t == VDIR ? "d" : t == VREG ? "f" : t == VLNK ? "l" : "?";
}

static void
say_stat(const char *what, const char *path, vnode_t vp, vfs_context_t ctx)
{
	struct vnode_attr va;

	VATTR_INIT(&va);
	VATTR_WANTED(&va, va_data_size);
	VATTR_WANTED(&va, va_mode);
	VATTR_WANTED(&va, va_uid);
	VATTR_WANTED(&va, va_gid);
	VATTR_WANTED(&va, va_modify_time);
	if (vnode_getattr(vp, &va, ctx) != 0) {
		SAY("%s %s ? error\n", what, path);
		return;
	}
	SAY("%s %s %04o %u:%u %llu %ld %s\n", what, type_of(vnode_vtype(vp)), va.va_mode & 07777, va.va_uid, va.va_gid,
	    (unsigned long long)va.va_data_size, (long)va.va_modify_time.tv_sec, path);
}

static void
cmd_stat(const char *path)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	int e = vnode_lookup(path, VNODE_LOOKUP_NOFOLLOW_ANY, &vp, ctx);

	if (e) {
		SAY("stat %s: error %d\n", path, e);
		return;
	}
	say_stat("stat", path, vp, ctx);
	vnode_put(vp);
}

/* "usb: ls T MODE UID:GID SIZE MTIME NAME" per entry, then "usb: ls end N PATH" */
static void
cmd_ls(const char *path)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t dvp = NULLVP;
	int e = vnode_lookup(path, VNODE_LOOKUP_NOFOLLOW_ANY, &dvp, ctx), eof = 0, count = 0;
	unsigned n = 0;

	if (e) {
		SAY("ls %s: error %d\n", path, e);
		return;
	}
	if (vnode_vtype(dvp) != VDIR) {
		say_stat("ls", path, dvp, ctx);
		vnode_put(dvp);
		SAY("ls end 1 %s\n", path);
		return;
	}
	char *buf = kalloc_data(8192, Z_WAITOK | Z_ZERO);
	char *full = kalloc_data(MAXPATHLEN, Z_WAITOK);
	uio_t uio = uio_create(1, 0, UIO_SYSSPACE, UIO_READ);
	if (!buf || !full || !uio) {
		e = ENOMEM;
	}
	while (!e && !eof) {
		uio_reset(uio, uio_offset(uio), UIO_SYSSPACE, UIO_READ);
		uio_addiov(uio, CAST_USER_ADDR_T(buf), 8192);
		e = VNOP_READDIR(dvp, uio, 0, &eof, &count, ctx);
		size_t got = 8192 - (size_t)uio_resid(uio);
		if (e || got == 0) {
			break;
		}
		for (size_t off = 0; off + offsetof(struct dirent, d_name) < got;) {
			struct dirent *d = (struct dirent *)(buf + off);
			char name[MAXNAMLEN + 1];

			if (d->d_reclen == 0) {
				break;
			}
			off += d->d_reclen;
			if (d->d_ino == 0 || d->d_namlen == 0 || d->d_namlen > MAXNAMLEN ||
			    (d->d_namlen == 1 && d->d_name[0] == '.') || (d->d_namlen == 2 && d->d_name[0] == '.' && d->d_name[1] == '.')) {
				continue;
			}
			memcpy(name, d->d_name, d->d_namlen);
			name[d->d_namlen] = 0;
			snprintf(full, MAXPATHLEN, "%s%s%s", path, path[strlen(path) - 1] == '/' ? "" : "/", name);
			vnode_t vp = NULLVP;
			if (vnode_lookup(full, VNODE_LOOKUP_NOFOLLOW_ANY, &vp, ctx) == 0) {
				say_stat("ls", name, vp, ctx);
				vnode_put(vp);
			} else {
				SAY("ls ? 0000 0:0 0 0 %s\n", name);
			}
			n++;
		}
	}
	if (uio) {
		uio_free(uio);
	}
	if (buf) {
		kfree_data(buf, 8192);
	}
	if (full) {
		kfree_data(full, MAXPATHLEN);
	}
	vnode_put(dvp);
	if (e) {
		SAY("ls %s: error %d after %u\n", path, e, n);
	}
	SAY("ls end %u %s\n", n, path);
}

/* for "get": opened for reading, its size; 0 or an errno */
int b2l_usb_file_open_read(const char *path, void **out, uint64_t *size);
int
b2l_usb_file_open_read(const char *path, void **out, uint64_t *size)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	struct vnode_attr va;

	if (!path_ok(path)) {
		return EINVAL;
	}
	int e = vnode_open(path, FREAD | O_NOFOLLOW, 0, 0, &vp, ctx);
	if (e) {
		return e;
	}
	if (vnode_vtype(vp) != VREG) {
		vnode_close(vp, FREAD, ctx);
		return EISDIR;
	}
	VATTR_INIT(&va);
	VATTR_WANTED(&va, va_data_size);
	e = vnode_getattr(vp, &va, ctx);
	if (e) {
		vnode_close(vp, FREAD, ctx);
		return e;
	}
	*size = (uint64_t)va.va_data_size;
	*out = vp;
	return 0;
}

/* for "put": PATH.b2l-put, created (replaced) with MODE; renamed over PATH by b2l_usb_file_close(..., true) */
int b2l_usb_file_open_write(const char *path, int mode, void **out);
int
b2l_usb_file_open_write(const char *path, int mode, void **out)
{
	vfs_context_t ctx = vfs_context_kernel();
	char tmp[MAXPATHLEN];
	vnode_t vp = NULLVP;

	if (!path_ok(path) || strlen(path) + 9 >= MAXPATHLEN) {
		return EINVAL;
	}
	snprintf(tmp, sizeof(tmp), "%s.b2l-put", path);
	int e = vnode_open(tmp, FREAD | FWRITE | O_CREAT | O_TRUNC | O_NOFOLLOW, mode & 07777, 0, &vp, ctx);
	if (e) {
		return e;
	}
	{   /* B1L-0466: the file keeps the owner of the one it replaces, else takes its folder's (a user's
	     * preferences or keychain pushed into /Users/NAME stay that user's; the console has no chown) */
		char owner[MAXPATHLEN];
		vnode_t ovp = NULLVP;
		strlcpy(owner, path, sizeof(owner));
		if (vnode_lookup(owner, 0, &ovp, ctx) != 0) {
			char *slash = strrchr(owner, '/');
			if (slash != NULL && slash != owner) {
				*slash = 0;
				(void)vnode_lookup(owner, 0, &ovp, ctx);
			}
		}
		if (ovp != NULLVP) {
			struct vnode_attr oa, na;
			VATTR_INIT(&oa);
			VATTR_WANTED(&oa, va_uid);
			VATTR_WANTED(&oa, va_gid);
			if (vnode_getattr(ovp, &oa, ctx) == 0) {
				VATTR_INIT(&na);
				VATTR_SET(&na, va_uid, oa.va_uid);
				VATTR_SET(&na, va_gid, oa.va_gid);
				(void)vnode_setattr(vp, &na, ctx);
			}
			vnode_put(ovp);
		}
	}
	*out = vp;
	return 0;
}

int b2l_usb_file_io(void *vp, bool writing, uint64_t off, void *buf, uint32_t n);
int
b2l_usb_file_io(void *vp, bool writing, uint64_t off, void *buf, uint32_t n)
{
	int resid = 0;
	int e = vn_rdwr(writing ? UIO_WRITE : UIO_READ, (vnode_t)vp, (caddr_t)buf, (int)n, (off_t)off, UIO_SYSSPACE, 0,
	    vfs_context_ucred(vfs_context_kernel()), &resid, current_proc());

	return e ? e : resid ? EIO : 0;
}

/* closes; for a put, the file is synced and renamed over PATH (keep: false drops it) */
int b2l_usb_file_close(void *vp, const char *put_path, bool keep);
int
b2l_usb_file_close(void *vp, const char *put_path, bool keep)
{
	vfs_context_t ctx = vfs_context_kernel();
	int e = 0;

	if (put_path == NULL) {
		return vnode_close((vnode_t)vp, FREAD, ctx);
	}
	char tmp[MAXPATHLEN];
	snprintf(tmp, sizeof(tmp), "%s.b2l-put", put_path);
	if (keep) {
		e = VNOP_FSYNC((vnode_t)vp, MNT_WAIT, ctx);
	}
	int ce = vnode_close((vnode_t)vp, FREAD | FWRITE, ctx);
	if (!keep) {
		(void)hakios_kernel_unlink(tmp, ctx);
		return 0;
	}
	if (!e) {
		e = ce;
	}
	if (!e) {
		e = hakios_kernel_rename(tmp, put_path, 1, ctx);
	}
	return e;
}

uint32_t b2l_usb_crc(uint32_t crc, const void *buf, size_t n);
uint32_t
b2l_usb_crc(uint32_t crc, const void *buf, size_t n)
{
	return crc32(crc, buf, n);
}

/* ---- the agent in SpringBoard ---- */

SYSCTL_DECL(_kern_redwood);
static char sb_request[1024];
static uint32_t sb_seq;
SYSCTL_STRING(_kern_redwood, OID_AUTO, usb_sb, CTLFLAG_RD | CTLFLAG_LOCKED, sb_request, sizeof(sb_request),
    "B1L-0378: the last request to b2l-springboard-v8's agent: SEQ VERB ARGS");

/* B1L-0382: frames the panel's controller has taken (drivers/iokit/MiniIOMobileFramebuffer.cpp), and those late, read by B2L Diag's UI perf at the
 * start and end of each phase: an app's display link says when the app drew, not when the screen showed it */
extern unsigned b2l_fb_swap_count(void);
extern unsigned b2l_fb_late_count(void);
static int
sysctl_b2l_fb_swaps SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1)
	unsigned v = arg2 ? b2l_fb_late_count() : b2l_fb_swap_count();

	return SYSCTL_OUT(req, &v, sizeof(v));
}
SYSCTL_PROC(_kern_redwood, OID_AUTO, b2l_fb_swaps, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN | CTLFLAG_ANYBODY, NULL, 0,
    sysctl_b2l_fb_swaps, "IU", "B1L-0382: frames shown since boot");
SYSCTL_PROC(_kern_redwood, OID_AUTO, b2l_fb_late, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN | CTLFLAG_ANYBODY, NULL, 1,
    sysctl_b2l_fb_swaps, "IU", "frames over 20 ms after the one before, pauses left out, since boot");

/* ---- lsreset ---- */

extern int b2l_usb_procs_kill(const char *name, int sig);   /* redwood_dwc3.c */
static unsigned ls_found, ls_renamed;
static long ls_stamp;          /* B1L-0379: in the names set aside, so that a second lsreset takes new ones */

static void
ls_container(const char *dir)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t dvp = NULLVP;
	int eof = 0, count = 0;
	char *buf = NULL, from[MAXPATHLEN], to[MAXPATHLEN];
	uio_t uio = NULL;

	if (vnode_lookup(dir, VNODE_LOOKUP_NOFOLLOW_ANY, &dvp, ctx) != 0) {
		return;
	}
	buf = kalloc_data(8192, Z_WAITOK | Z_ZERO);
	uio = uio_create(1, 0, UIO_SYSSPACE, UIO_READ);
	while (buf && uio && !eof) {
		uio_reset(uio, uio_offset(uio), UIO_SYSSPACE, UIO_READ);
		uio_addiov(uio, CAST_USER_ADDR_T(buf), 8192);
		if (VNOP_READDIR(dvp, uio, 0, &eof, &count, ctx) != 0) {
			break;
		}
		size_t got = 8192 - (size_t)uio_resid(uio);
		if (got == 0) {
			break;
		}
		for (size_t off = 0; off + offsetof(struct dirent, d_name) < got;) {
			struct dirent *d = (struct dirent *)(buf + off);
			char name[MAXNAMLEN + 1];

			if (d->d_reclen == 0) {
				break;
			}
			off += d->d_reclen;
			if (d->d_namlen < 9 || d->d_namlen > MAXNAMLEN) {
				continue;
			}
			memcpy(name, d->d_name, d->d_namlen);
			name[d->d_namlen] = 0;
			bool ls = false;
			for (char *c = name; *c; c++) {
				ls |= strncmp(c, "LaunchServices", 14) == 0;
			}
			if (!ls || strcmp(name + d->d_namlen - 8, ".csstore") != 0) {
				continue;
			}
			ls_found++;
			snprintf(from, sizeof(from), "%s%s", dir, name);
			snprintf(to, sizeof(to), "%s%s.b2l-usb-%ld-%u", dir, name, ls_stamp, ls_found);
			int e = hakios_kernel_rename(from, to, 0, ctx);
			ls_renamed += e == 0;
			SAY("lsreset: %s %s (%d)\n", from, e == 0 ? "set aside" : "kept", e);
		}
	}
	if (uio) {
		uio_free(uio);
	}
	if (buf) {
		kfree_data(buf, 8192);
	}
	vnode_put(dvp);
}

static void
cmd_lsreset(bool springboard)
{
	static const char root[] = "/private/var/mobile/Containers/Data/InternalDaemon/";
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t dvp = NULLVP;
	int eof = 0, count = 0;
	char *buf = kalloc_data(8192, Z_WAITOK | Z_ZERO), dir[MAXPATHLEN];
	uio_t uio = uio_create(1, 0, UIO_SYSSPACE, UIO_READ);

	struct timeval tv;

	microtime(&tv);
	ls_stamp = (long)tv.tv_sec;
	ls_found = ls_renamed = 0;
	if (buf && uio && vnode_lookup(root, VNODE_LOOKUP_NOFOLLOW_ANY, &dvp, ctx) == 0) {
		/* the names first (the walk below opens other directories) */
		char (*uuids)[64] = kalloc_data(256 * 64, Z_WAITOK | Z_ZERO);
		unsigned n = 0;
		while (uuids && !eof && n < 256) {
			uio_reset(uio, uio_offset(uio), UIO_SYSSPACE, UIO_READ);
			uio_addiov(uio, CAST_USER_ADDR_T(buf), 8192);
			if (VNOP_READDIR(dvp, uio, 0, &eof, &count, ctx) != 0) {
				break;
			}
			size_t got = 8192 - (size_t)uio_resid(uio);
			if (got == 0) {
				break;
			}
			for (size_t off = 0; off + offsetof(struct dirent, d_name) < got && n < 256;) {
				struct dirent *d = (struct dirent *)(buf + off);

				if (d->d_reclen == 0) {
					break;
				}
				off += d->d_reclen;
				if (d->d_namlen > 0 && d->d_namlen < 64 && d->d_name[0] != '.') {
					memcpy(uuids[n], d->d_name, d->d_namlen);
					uuids[n++][d->d_namlen] = 0;
				}
			}
		}
		vnode_put(dvp);
		for (unsigned i = 0; uuids && i < n; i++) {
			snprintf(dir, sizeof(dir), "%s%s/Library/Caches/", root, uuids[i]);
			ls_container(dir);
		}
		if (uuids) {
			kfree_data(uuids, 256 * 64);
		}
	}
	if (uio) {
		uio_free(uio);
	}
	if (buf) {
		kfree_data(buf, 8192);
	}
	/* B1L-0379: lsd alone by default: SpringBoard stopped shows the spinner on black (the owner took it for a crash) */
	SAY("lsreset: %u stores found, %u set aside; lsd %d, SpringBoard %d stopped\n", ls_found, ls_renamed,
	    b2l_usb_procs_kill("lsd", 9), springboard ? b2l_usb_procs_kill("SpringBoard", 9) : 0);
}
#include "b2l_soc.h"
/* ---- reboot ----
 *
 * B1L-0380: XNU ends every restart (the console's, Settings', launchd's) in PEHaltRestart(), which calls PE_halt_restart:
 * nobody set it on this port, so a restart stopped on iOS's shutdown spinner (0379). The reset here is the one the
 * port's loader already makes (XnuLoader BootMenuEfi.c, B1L-0217), from Samsung's exynos9820 kernel:
 *   exynos-reboot.c: RST_STAT (PMU 0x0404) = 0, then SWRESET (PMU 0x3A00) = 1 << 1;
 *   recovery asked of the bootloader before it: INFORM3 (0x080C) = 0x12345674 (sec_reboot.c, SEC_RESET_REASON_RECOVERY)
 *   and SYSIP_DAT0 (0x0810) = 0xFF (exynos-reboot.c, REBOOT_MODE_RECOVERY).
 * The PMU is the SoC's (0x15860000), not the PMIC. Only these four registers are written; the two recovery values are
 * read back, and on a mismatch nothing more is written (the phone stays on the spinner, as before). Halt and panic are
 * left as they were (a panic keeps waiting, its log is read in TWRP).
 */
#define PMU_BASE                ((uint32_t)B2L_SOC_PMU_PA)
#define PMU_RST_STAT            0x0404u
#define PMU_INFORM3             0x080Cu
#define PMU_SYSIP_DAT0          0x0810u
#define PMU_SWRESET             0x3A00u
#define SWRESET_TRIGGER         (1u << 1)
#define RESET_RECOVERY          0x12345674u
#define REBOOT_RECOVERY         0xFFu

extern void hakios_ufs_close(void);     /* ufs.c: no request of the storage left half way */
extern void hakios_var_orderly_end(void);       /* ufs.c: the data volume's last changes on the flash */

static volatile uint8_t *pmu;   /* mapped once at boot: the restart path must not allocate */
static bool to_recovery;

static int
b2l_halt_restart(unsigned int type)
{
	if (type != kPERestartCPU || pmu == NULL) {
		return -1;
	}
	volatile uint32_t *inform3 = (volatile uint32_t *)(pmu + PMU_INFORM3);
	volatile uint32_t *dat0 = (volatile uint32_t *)(pmu + PMU_SYSIP_DAT0);

	printf("B2L RESET: %s; INFORM3 %08x SYSIP_DAT0 %08x RST_STAT %08x before\n", to_recovery ? "to recovery" : "restart",
	    *inform3, *dat0, *(volatile uint32_t *)(pmu + PMU_RST_STAT));
	if (to_recovery) {
		*inform3 = RESET_RECOVERY;
		*dat0 = REBOOT_RECOVERY;
		if (*inform3 != RESET_RECOVERY || *dat0 != REBOOT_RECOVERY) {
			printf("B2L RESET: recovery values read back %08x %08x: no reset\n", *inform3, *dat0);
			return -1;
		}
	}
	hakios_ufs_close();
	*(volatile uint32_t *)(pmu + PMU_RST_STAT) = 0;
	*(volatile uint32_t *)(pmu + PMU_SWRESET) = SWRESET_TRIGGER;
	delay(500 * 1000);
	printf("B2L RESET: SWRESET did not reset\n");
	return -1;
}

void b2l_reset_install(void);
void
b2l_reset_install(void)
{
	int on = 1;

	PE_parse_boot_argn("b2l_reset", &on, sizeof(on));
	/* HakiOS port: put in front of the kernel's own (a PSCI reset cannot ask S-Boot for recovery) */
	if (!on) {
		printf("B2L RESET: not installed (b2l_reset=%d, PE_halt_restart %s)\n", on, PE_halt_restart ? "already set" : "unset");
		return;
	}
	pmu = (volatile uint8_t *)ml_io_map(PMU_BASE, 0x4000);
	PE_halt_restart = b2l_halt_restart;
	printf("B2L RESET: installed (PMU %s)\n", pmu ? "mapped" : "NOT mapped");
}

static volatile bool var_ended;

static void
var_end_thread(__unused void *arg, __unused wait_result_t wr)
{
	hakios_var_orderly_end();
	var_ended = true;
}

static void
reboot_thread(void *arg, __unused wait_result_t wr)
{
	thread_t t;

	IOSleep(500);           /* the answer goes out first */
	to_recovery = arg != NULL;
	/*
	 * HakiOS port: the PMU reset at once. reboot_kernel()'s way (every process stopped, the disks synced, then
	 * PE_halt_restart) never got there on this port: the phone stayed on iOS. The data volume on the flash (var_apfs=1)
	 * is committed first, in a thread of its own: 10 s at most, so that one that hangs does not keep the phone from TWRP
	 * (what it had not committed is lost, the volume is whole).
	 */
	if (kernel_thread_start(var_end_thread, NULL, &t) == KERN_SUCCESS) {
		thread_deallocate(t);
		for (int i = 0; i < 1000 && !var_ended; i++) {
			IOSleep(10);
		}
		printf("B2L RESET: the data volume %s\n", var_ended ? "is committed" : "DID NOT COMMIT in 10 s");
	}
	(void)b2l_halt_restart(kPERestartCPU);
	reboot_kernel(RB_AUTOBOOT, NULL);
}

extern void b2l_task_wchan(task_t task, int pid, void (*out)(const char *line)); /* loader_return.c */

static void
say_line(const char *line)
{
	printf("%s", line);
}

/* ---- the console's commands of this file: true when LINE was one ---- */

bool b2l_usb_tools_console(const char *line, char *arg);
bool
b2l_usb_tools_console(const char *line, char *arg)
{
	vfs_context_t ctx = vfs_context_kernel();

	if (strcmp(line, "ls") == 0 || strcmp(line, "stat") == 0 || strcmp(line, "mkdir") == 0 || strcmp(line, "rm") == 0 ||
	    strcmp(line, "rmdir") == 0) {
		if (!path_ok(arg)) {
			SAY("%s: an absolute path, without \"..\"\n", line);
			return true;
		}
		if (strcmp(line, "ls") == 0) {
			cmd_ls(arg);
		} else if (strcmp(line, "stat") == 0) {
			cmd_stat(arg);
		} else if (strcmp(line, "mkdir") == 0) {
			int e = hakios_kernel_mkdir(arg, 0755, ctx);
			SAY("mkdir %s: %s (%d)\n", arg, e == 0 ? "done" : e == EEXIST ? "exists" : "error", e);
		} else if (strcmp(line, "rm") == 0) {
			int e = hakios_kernel_unlink(arg, ctx);
			SAY("rm %s: %s (%d)\n", arg, e == 0 ? "done" : "error", e);
		} else {
			int e = hakios_kernel_rmdir(arg, ctx);
			SAY("rmdir %s: %s (%d)\n", arg, e == 0 ? "done" : "error", e);
		}
		return true;
	}
	if (strcmp(line, "mv") == 0) {
		char *to = arg;
		while (*to && !(to[0] == ' ' && to[1] == '/')) { /* a name may hold spaces: "Application Support" */
			to++;
		}
		if (*to == ' ') {
			*to++ = 0;
		}
		if (!path_ok(arg) || !path_ok(to)) {
			SAY("mv FROM TO: absolute paths; TO must not exist\n");
			return true;
		}
		int e = hakios_kernel_rename(arg, to, 0, ctx);
		SAY("mv %s %s: %s (%d)\n", arg, to, e == 0 ? "done" : "error", e);
		return true;
	}
	if (strcmp(line, "wchan") == 0) {
		int pid = (int)strtol(arg, NULL, 10);
		proc_t p = pid > 0 ? proc_find(pid) : PROC_NULL;

		if (p == PROC_NULL) {
			SAY("wchan: no process %d\n", pid);
			return true;
		}
		b2l_task_wchan(proc_task(p), pid, say_line);
		proc_rele(p);
		SAY("wchan %d done\n", pid);
		return true;
	}
	if (strcmp(line, "sb") == 0) {
		if (*arg == 0 || strlen(arg) > sizeof(sb_request) - 16) {
			SAY("sb launch ID | open URL | apps | register PATH | unregister PATH\n");
			return true;
		}
		sb_seq++;
		snprintf(sb_request, sizeof(sb_request), "%u %s", sb_seq, arg);
		SAY("sb %u queued: %s\n", sb_seq, arg);
		return true;
	}
	if (strcmp(line, "lsreset") == 0) {
		cmd_lsreset(strcmp(arg, "sb") == 0);
		return true;
	}
	if (strcmp(line, "reboot") == 0) {
		thread_t t;
		bool recovery = strcmp(arg, "recovery") == 0;

		if (*arg && !recovery) {
			SAY("reboot [recovery]\n");
			return true;
		}
		if (PE_halt_restart != b2l_halt_restart || pmu == NULL) {
			SAY("reboot: no reset on this kernel (B2L RESET not installed): nothing done\n");
			return true;
		}
		SAY("reboot: now%s\n", recovery ? ", to recovery" : "");
		if (kernel_thread_start(reboot_thread, recovery ? (void *)1 : NULL, &t) == KERN_SUCCESS) {
			thread_deallocate(t);
		}
		return true;
	}
	return false;
}
