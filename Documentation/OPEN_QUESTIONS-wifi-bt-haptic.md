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

## boot-hw6 and hw7: Safari, Settings' freeze, the clock

- **Headphones.** Confirmed by the owner: sound in Bluetooth headphones once the system image has BTAudioHALPlugin.driver.
- **Safari.** Seen on hw6: every WebContent process ended by SIGILL, 0.4 to 3.4 s after its start. Likely cause: user space's
  IC IVAU with no clean of the D-cache (00c46d4a). On hw7 the clean is done (the log's "first cache operation of user space");
  no page load was in the logs read, so the repair is not confirmed.
- **Clock.** Proven by disassembly: libdispatch's dispatch_time_from_nsec() holds 24 MHz ("* 3 / 125"), the S10 counts 26
  MHz (hw.tbfrequency read: 26000000). Seen: Settings asks SpotlightKnowledge for its status some 70 times a second from
  its main thread, though every branch of that loop ends in Clock.sleep(); BackgroundShortcuts' heartbeat has no pause.
  8c7ebd94 gives iOS 24 MHz. Not run yet: hw.tbfrequency must read 24000000, and `top` show the two idle. Whether axassetsd
  (118 % of a core on hw7) and the 0:00 recordings come from the same is not known.
- **Joining.** The iOS log of hw6: "No configured known networks": /var is in RAM, so each boot starts with no network known
  and nothing rejoins by itself. One join timed (hw5): 2.75 s to associate, about 2 s more to the DHCP answer. No failed join
  is in any log read. 89e7e3a5 asks for the known channel first; not run yet.
- **Lost frames.** 1559 out during a 24 MB download with 32 transmit buffers; 255 now (89e7e3a5), not measured yet:
  `tools/wifi-test.sh` does it, once the small image has net_test's `serve` job.
- **Reading iOS's log.** /private/var/db/diagnostics (Persist, timesync, version.plist) pulled into a .logarchive opens in the
  Mac's `log show` with an Info.plist of OSArchiveVersion 5; the phone's shared cache is ios27/dyld-strip, not dsc-24B119.

## boot-hw11: the Wi-Fi page, joining again, white icons

- **The 10 s blocks of the Wi-Fi page.** Seen: Settings' main thread in `wifiPasswordSharingAvailability`, "timed out" 10.00 s
  later, four times; sharingd's main thread silent from its start; identityservicesd's main thread waiting 10 s and more on
  mobileactivationd, which aborted at every question in our libhakios-mad. 033a60f3 mends the last. Not run yet. That sharingd
  waits for identityservicesd (IDSContinuity, in SDActivityAdvertiser's init) is read from its code, no stack was taken.
- **Joining again.** Seen: the known networks are written to the plist and the password to the keychain at the first join; before
  it wifid says EmptyKnownNetworksList. By the code both outlive a reboot with var_apfs=1: init removes neither, and
  MiniAppleKeyStore wraps with a fixed pattern (so the password lies in the flash as good as in plaintext). At the second boot
  securityd must not say "SecDbMetadataKeyStore: unable to use key". Not known: a join after Wi-Fi off and on, or after the
  network was out of range, within one boot; no log read holds one.
- **White icons.** Seen: iconservicesagent is refused a Metal device (`-iconservicesagent` in /var/local/mtl2-clients), CoreImage
  then has no renderer and CoreUI fails 17 times to draw the glyph of an icon ("failed to produce foreground layer"). That
  these are the white icons on the screen is likely, not checked.
- **spaceattributiond** ends by itself every 10 s: /private/var does not say it maps clones (VOL_CAP_FMT_CLONE_MAPPING). Left.
