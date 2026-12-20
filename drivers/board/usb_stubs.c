/*
 * HakiOS port: what the USB console (redwood_dwc3.c, usb_exynos9820.c, usb_tools.c; from the ios-27 branch's
 * drivers/usb, Jesvi-iOS's APSL 2.0 driver) asks of the rest of the kernel on the Galaxy S10. Hardware this port does
 * not drive answers so. The log tap is the console's (osfmk/console/serial_console.c, hakios_console_tap).
 */
#include <stdbool.h>
#include <stdint.h>
#include <sys/errno.h>
#include <sys/systm.h>
#include <sys/sysctl.h>

#define NOT_HERE(name) printf("usb> %s: not on this phone\n", name)

SYSCTL_NODE(_kern, OID_AUTO, redwood, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "USB console (S10)");

void redwood_abox_console(__unused const char *a) { NOT_HERE("abox"); }
void redwood_bt_console(__unused const char *a) { NOT_HERE("bt"); }
void redwood_cs47l93_console(__unused const char *a) { NOT_HERE("codec"); }
void redwood_ssp_console(__unused const char *a) { NOT_HERE("shub"); }
void redwood_sta_console_scan(void) { NOT_HERE("wifi scan"); }
void redwood_wifi_report(__unused bool first) { }
void redwood_net_console_ip(void) { NOT_HERE("wifi ip"); }
void redwood_net_console_ping(__unused const char *a) { NOT_HERE("wifi ping"); }
void redwood_net_console_dns(__unused const char *a) { NOT_HERE("wifi dns"); }
void redwood_net_console_tcp(__unused const char *a) { NOT_HERE("wifi tcp"); }
void redwood_net_console_stat(void) { NOT_HERE("wifi stat"); }
void redwood_net_console_names(__unused const char *a) { NOT_HERE("wifi names"); }
void redwood_ufs_summary(__unused const char *when, __unused int how) { }
void redwood_exynos_cpufreq_touch(void) { }
void redwood_adreno_stop(void) { }
void redwood_wifi_stop(void) { }
void redwood_adsp_stop(void) { }
void redwood_var_save_on_return(void) { }
int redwood_panel_brightness(__unused int level) { return ENODEV; }
void redwood_max77705_usb_close(void) { }
void redwood_max77705_usb_console(__unused const char *a) { NOT_HERE("usb muic"); }
/* the network and mux functions stay off (usb_ecm=0, usb_mux=0): nothing to feed */
void redwood_usbmux_link(__unused bool up) { }
bool redwood_usbmux_rx(__unused const uint8_t *p, __unused size_t n) { return false; }
size_t redwood_usbmux_tx(__unused uint8_t *p, __unused size_t n) { return 0; }
void redwood_usbnet_link(__unused bool up) { }
void redwood_usbnet_rx(__unused const uint8_t *frame, __unused size_t length) { }
size_t redwood_usbnet_tx_take(__unused uint8_t *buf, __unused size_t cap) { return 0; }
volatile int redwood_display_is_on = 1;

struct redwood_usb_glue;
const struct redwood_usb_glue *redwood_usb_glue_exynos990(void);
const struct redwood_usb_glue *redwood_usb_glue_exynos990(void) { return NULL; }

/* every console character goes to the tap from now on (no history: the log before is in dqmdbg / last_kmsg) */
extern void (*volatile hakios_console_tap)(char c);
uint32_t loader_log_tap_set(void (*tap)(char c), void (*history)(const char *text, uint32_t len));
uint32_t
loader_log_tap_set(void (*tap)(char c), __unused void (*history)(const char *text, uint32_t len))
{
	hakios_console_tap = tap;
	return 0;
}

/* the screen: HakiOS scales iOS's picture into the boot framebuffer, which "shot" reads when these say nothing */
int b2l_fb_scanout(uint64_t *pa, uint32_t *bytes_per_row);
int b2l_fb_scanout(__unused uint64_t *pa, __unused uint32_t *bytes_per_row) { return 0; }
unsigned b2l_fb_swap_count(void);
unsigned b2l_fb_swap_count(void) { return 0; }
uint32_t b2l_fb_shown_surface(void);
uint32_t b2l_fb_shown_surface(void) { return 0; }
int b2l_surface_shot_info(uint32_t id, uintptr_t *base, uint32_t *width, uint32_t *height, uint32_t *rowbytes);
int b2l_surface_shot_info(__unused uint32_t id, __unused uintptr_t *base, __unused uint32_t *width,
    __unused uint32_t *height, __unused uint32_t *rowbytes) { return ENOTSUP; }
/* "top" and "wchan" lean on the old kernel's profiler: not here */
#include <mach/mach_types.h>
void b2l_task_wchan(task_t task, int pid, void (*out)(const char *line));
void b2l_task_wchan(__unused task_t task, __unused int pid, void (*out)(const char *line)) { out("wchan: not in this kernel\n"); }
void b2l_ktop(void (*out)(const char *, ...), uint64_t span_ns);
void b2l_ktop(void (*out)(const char *, ...), __unused uint64_t span_ns) { out("top: not in this kernel\n"); }
/* the camera's shots (camshot, irshot): no camera driver in this kernel */
const char *redwood_exynos_camera_shot(uint32_t n, int p);
const char *redwood_exynos_camera_shot(__unused uint32_t n, __unused int p) { return "no camera driver in this kernel"; }
const char *redwood_exynos_iris_shot(uint32_t n);
const char *redwood_exynos_iris_shot(__unused uint32_t n) { return "no iris camera in this kernel"; }
