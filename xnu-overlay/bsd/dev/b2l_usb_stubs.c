/*
 * B1L-0376: what the USB gadget driver (redwood_dwc3.c, from Jesvi-iOS, APSL 2.0) asks of the rest of Jesvi's kernel,
 * for the Galaxy S10. The console commands for hardware this tree drives elsewhere (or not at all) say so; the log tap is
 * B2L's console ring (osfmk/arm64/b2l_persistent_log.c); "return" does nothing (there is no loader to return to).
 * After Jesvi-iOS's redwood_usb_stubs.c.
 */
#include <stdbool.h>
#include <stdint.h>
#include <sys/errno.h>
#include <sys/systm.h>
#include <sys/sysctl.h>

#define NOT_HERE(name) printf("usb> %s: not on this phone\n", name)

SYSCTL_NODE(_kern, OID_AUTO, redwood, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "USB gadget link (B1L-0376)");

void redwood_abox_console(__unused const char *a) { NOT_HERE("abox"); }
void redwood_bt_console(__unused const char *a) { NOT_HERE("bt"); }
void redwood_cs47l93_console(__unused const char *a) { NOT_HERE("codec"); }
void redwood_ssp_console(__unused const char *a) { NOT_HERE("shub"); }
void redwood_sta_console_scan(void) { NOT_HERE("wifi scan"); }
void redwood_wifi_report(__unused bool first) { }   /* B1L-0377: said on every connection, nothing to say here */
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
/* B1L-0378: touch, button, redwood_touch_post and redwood_fb_scanned are b2l_usb_tools.c's */
const char *redwood_exynos_camera_shot(__unused uint32_t n, __unused int p) { return "no camera driver on this phone"; }
const char *redwood_exynos_iris_shot(__unused uint32_t n) { return "no iris camera on this phone"; }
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
/* the S20's glue is not built here: usb_gadget_soc=exynos990 finds none */
struct redwood_usb_glue;
const struct redwood_usb_glue *redwood_usb_glue_exynos990(void);
const struct redwood_usb_glue *redwood_usb_glue_exynos990(void) { return NULL; }

/* the log: every character B2L's console ring gets goes to the tap too (b2l_persistent_log.c) */
extern void (*volatile b2l_log_tap)(char c);
uint32_t loader_log_tap_set(void (*tap)(char c), void (*history)(const char *text, uint32_t len));
uint32_t
loader_log_tap_set(void (*tap)(char c), __unused void (*history)(const char *text, uint32_t len))
{
	b2l_log_tap = tap;   /* shortcut: no history (the ring is on SYSTEM, read from TWRP); only what comes from now on */
	return 0;
}
void loader_log_line(const char *line);
void
loader_log_line(const char *line)
{
	printf("%s", line);
}
void loader_return(void);
void
loader_return(void)
{
	printf("usb: \"return\" does nothing on the S10\n");
}
