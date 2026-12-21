# Galaxy S10: Wi-Fi, Bluetooth and haptics, open questions

Nothing in s10_haptic.c, s10_bt.c or S10Wifi.cpp has run on the phone under HakiOS yet. The hardware sequences are
the old iOS port's (beyond2lte-ios-refactor, branch ios-27), where they ran; what follows is what changed with
HakiOS, or what nobody checked.

## Haptics (s10_haptic=1)

- The old port read the MAX77705 after the battery thread had used the same bus for 20 s; here the motor's thread is
  the bus's only user. If HakiOS ever drives the MAX77705 (charger, fuel gauge, MUIC) from another driver, the two
  need one lock.
- S-Boot's state: the driver insists on MAINCTRL1 BIASEN set and MCONFIG = 0x82 as the old port found it (0356). If
  HakiOS's loader leaves it otherwise, the log says so and nothing runs; the value then has to be looked at, not
  forced.
- The PWM pin (TOUT1) is not muxed here: the old port relied on S-Boot's mux too and a pulse was felt (0359).
- iOS's side: the old port never got a vibration from iOS (the Actuator never started). HakiOS starts it with
  AHSFirmwareReadyNotifier (BoardHaptics.cpp) and the /product/haptics node its loader always writes; that this works
  with the iPhone12,1 identity on the S10 is not checked.
- The duty is 50 % to 75 % (the old port's), full from a third of full scale (haptic.c's finding that Darwin's
  waveforms are soft). Whether a 30 ms tap is felt as a tap or a buzz on this LRA is not known.

## Bluetooth (s10_bt=1)

- The old port carried H4 bytes on a kernel control of its own name with transport-encoding 1 (H4) and a BlueTool
  stand-in; HakiOS's bt_host.c uses H4BC (transport-encoding 3, Skywalk channel). The BCM4375 behind H4BC is new.
- bt_host.c's default quirks (bt_quirks) answer every vendor command (OGF 0x3f) in the kernel and rewrite Broadcom's
  multi-core scan as HCI extended scan. Written for non-Broadcom chips; the BCM4375 is Broadcom. If scanning or
  pairing fails, try bt_quirks without BT_Q_SCAN (0x40) first.
- The UART stays at 115200 (the old port's choice; 0xfc18 is answered in the kernel and never reaches the chip). The
  old port played A2DP at that speed; HakiOS may need more. Not changed.
- The address written is the loader's /chosen mac-address-bluetooth0 (Write_BD_ADDR 0xfc01, reversed to HCI order as
  the old port did), not the chip's own.
- The old port waited for the Wi-Fi seed plus 30 s before raising BT_EN. Here s10_bt_delay (20 s) is the only wait;
  with s10_wifi=1 too, whether BT_EN during the Wi-Fi download disturbs either is not known.
- No HOST_WAKE / BT_WAKE low-power handling: BT_WAKE stays high while Bluetooth runs, as in the old port.

## Wi-Fi (s10_wifi=1)

- The PCIe link bring-up assumes the clocks, power domains and PHY isolation as S-Boot and the old loader left them.
  HakiOS's loader is different; the CMU/PMU audit lines at the start of the log tell. A PCIe access to an endpoint
  that is not there can be an SError (a panic): the driver only reads the endpoint after the ELBI link-up bit.
- The firmware files: the old port used the phone's system/fw.bin (= bcmdhd_sta.bin_b1), nvram.txt
  (= nvram.txt_CS01_semco_b1) and clm.blob (= bcmdhd_clm.blob). They go into userland/fw-wifi/ as bcm4375-fw.bin,
  bcm4375-nvram.txt, bcm4375-clm.blob.
- The address is the loader's mac-address-wifi0 (MobileGestalt's), not the phone's EFS address the old port used.
- The country defaults to FR (the old port's wifi.conf); s10_wifi_country=XX changes it.
- HakiOS's sta.h adds quality() and the state's noise/rate/country fields; the old driver fills none (quality is
  NULL), so Settings shows no rate.
- No standing network from a file (wifi.c's fw/network): only what Darwin asks for is joined.
