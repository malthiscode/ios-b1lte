# beyond1lte: open questions

Doubts, not facts. Each is to be settled on the phone before it is relied on.

1. **Where S-Boot puts the kernel.** The boot image's header addresses (0x10008000 ...) are not RAM on this phone,
   and the Mu BootShim boots with text_offset = 0xC9000000, so S-Boot seems to ignore both and load at a fixed
   address (0x80080000 for Linux?). OpenDuet is position independent; it fails cleanly if it lands over the payload.
2. **The RAM disk's size.** The stock ramdisk is 0xD16000 bytes at 0x89000000; ours is about 25 MB
   (0x89000000..0x8A83A670). It is not known whether S-Boot limits it.
3. **The exception level at entry.** OpenDuet prints it ("EL"). Samsung's UH (0x87000000) is started by Linux,
   not by S-Boot, as far as the tree shows; to be checked.
4. **The GIC's target byte.** The kernel reads its CPU interface number from the banked GICD_ITARGETSR0..7 and
   panics when it is not one bit; on a GIC-400 it should be one bit for each core.
5. **The secondary cores.** The PSCI ids are 0..5 then 0x100, 0x101; soc.dtsi has the table. The second A55 reads the first
   M4's MPIDR, 0x100, and is started with `core_twin=1` only, told by its MIDR: not tried on a phone. The first A55 stays the
   loader's until the kernel has a UFS driver of its own (Documentation/s10-hardware-research.md, 5.3).
6. **The framebuffer's colour order.** S-Boot's DECON window format is not read; colours may be swapped (cosmetic).
7. **Darwin.** No iPhone identity (DeviceTree.bin from an IPSW) is on this machine, so the loader is built with the
   placeholder: the kernel can start, Darwin cannot. And there is no root: no UFS for Exynos in OpenDuet or the kernel.
