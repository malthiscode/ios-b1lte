/* HakiOS port: the USB driver's (redwood_dwc3.c, usb_tools.c) names for the input events, HakiOS's own (sys/board/input.h) */
#ifndef _REDWOOD_INPUT_H_
#define _REDWOOD_INPUT_H_
#include <sys/board/input.h>
#define REDWOOD_TOUCH_DOWN         HAKIOS_TOUCH_DOWN
#define REDWOOD_TOUCH_MOVE         HAKIOS_TOUCH_MOVE
#define REDWOOD_TOUCH_UP           HAKIOS_TOUCH_UP
#define REDWOOD_BUTTON_DOWN        HAKIOS_BUTTON_DOWN
#define REDWOOD_BUTTON_UP          HAKIOS_BUTTON_UP
#define REDWOOD_BUTTON_LOCK        HAKIOS_BUTTON_LOCK
#define REDWOOD_BUTTON_VOLUME_UP   HAKIOS_BUTTON_VOLUME_UP
#define REDWOOD_BUTTON_VOLUME_DOWN HAKIOS_BUTTON_VOLUME_DOWN
#define REDWOOD_BUTTON_HOME        HAKIOS_BUTTON_HOME
#include <stdint.h>
void redwood_touch_post(uint32_t type, uint32_t finger, uint32_t x, uint32_t y);   /* usb_tools.c */
#endif
