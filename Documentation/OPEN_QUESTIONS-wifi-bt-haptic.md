# Galaxy S10: Wi-Fi, Bluetooth and haptics, open questions

On the phone (boot-hw2): the motor works, Wi-Fi networks and Bluetooth devices are listed, headphones connect without
sound, and joining a network failed. The causes found since are fixed and not run yet. The hardware sequences are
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
- Headphones without sound (boot-hw2): the image had no BTAudioHALPlugin.driver, the audio server's side of Bluetooth
  (darwin/tools/select-system.py leaves it in now). Whether that is all is not known: no log of that connection was kept.
  The "bt: link ... asks for a channel of" lines tell whether SDP and AVDTP happen.
- bt_quirks stays at 0xff. 0x40 (BT_Q_SCAN) is what makes a scan happen: bluetoothd scans an iPhone12,1's chip with
  0xfe37/0xfe29, which it carries out as HCI's 0x2041/0x2042; without it, 0x01 answers them "done" and nothing scans.
  Whether the BCM4375 itself knows 0xfe37/0xfe29 (then neither would be needed) is not known; the old port's bluetoothd
  took another path (H4, vendor commands sent to the chip, only the ones it refused answered). 0x01 also keeps the
  audio routing commands (SCO, A2DP) from the chip: calls or headphones may need some of them.
- The UART stays at 115200 (the old port's choice; 0xfc18 is answered in the kernel and never reaches the chip). The
  old port played A2DP at that speed; HakiOS may need more. Not changed.
- The address written is the loader's /chosen mac-address-bluetooth0 (Write_BD_ADDR 0xfc01, reversed to HCI order as
  the old port did), not the chip's own.
- The old port waited for the Wi-Fi seed plus 30 s before raising BT_EN. Here s10_bt_delay (20 s) is the only wait;
  with s10_wifi=1 too, whether BT_EN during the Wi-Fi download disturbs either is not known.
- No HOST_WAKE / BT_WAKE low-power handling: BT_WAKE stays high while Bluetooth runs, as in the old port.

## Wi-Fi (s10_wifi=1)

- The rings and buffers are at +96 MB of the loader's low-DMA window (lowdma=), as the old port kept them below 4 GB
  (0x83f2c000). The ring descriptors have 64-bit addresses, so the chip may reach memory above 4 GB; whether the
  Exynos root complex lets it was not tried. The window mapped cacheable by io_map() is new on this kernel. Its other
  users: the display (0 to 34 MB), the sound (128 KB at 64 MB, the microphone at 80 MB); nothing enforces that split.
- Joining: WPA2 with a passphrase and open networks only. A WPA2/WPA3 network is joined as WPA2; a WPA3-only one, or one
  that requires protected frames, is refused with the reason said ("B2L WIFI JOIN: the access point: ...").
- Automatic joins: a scan's result gives our channel flags, not the ones asked for. The old port found that iOS 26 drops
  such results from its automatic scans ("All scan results are filtered out"); not checked on 27.2.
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

## boot-hw4: joined without internet, recordings of 0:00

- **Wi-Fi.** Seen: deauthentications with reason 15 (4-way handshake timeout) about every 14 s, each followed by the
  firmware joining again by itself, no key message answered, iOS's scans refused (-25, -16). Changed: key messages are
  answered after the join too, `roam_off` is set, and a lost network stops the radio. Not known: what ended the first
  association (the join is not in the log), whether an address was ever given, and why configd was started again once.
- **Microphone.** Seen: 19.73 s of 19.80 s of sound reached iOS (peak 1928 of 32768), and the waveform followed the
  voice. Voice Memos taps the input itself, converts the rate and gives the buffers to `RCAssetWriter`; its errors
  ("writeFromBuffer failed", "Failed to convert") go to iOS's own log, which the console does not show. Not known: which
  of them happens. The size of the .m4a or .qta file left on the phone separates an empty file from one written and
  then badly registered. The system image leaves out no audio converter and nothing of Voice Memos.
