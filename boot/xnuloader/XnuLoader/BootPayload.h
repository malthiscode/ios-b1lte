// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef B2L_BOOT_PAYLOAD_H
#define B2L_BOOT_PAYLOAD_H
#include <Uefi.h>
#define B2L_BOOT_SEED_SIZE 256U

// Returns an AllocatePool-owned Mach-O buffer from the current BOOT image.
// This path only reads storage. It never opens a device for writing.
// Which: 0 = first trailer payload (iOS), 1 = the payload right after it (macOS). A missing second payload is
// NOT_FOUND for macOS only; it never falls back to the first one.
EFI_STATUS B2lLoadBootPayload(UINTN Which, VOID **Kernel, UINTN *KernelSize, UINT8 Seed[B2L_BOOT_SEED_SIZE], UINT8 WifiMac[6]);
// Public LUN identity from the actual loaded BOOT partition's parent path.
// Returns NOT_FOUND for filesystem fallback or an unrecognized controller.
EFI_STATUS B2lGetBootUfsLun(UINT32 *Lun);
// B1L-0395: 1 when the BOOT Android header cmdline starts with "b2l_default_os=macos", 2 with "b2l_default_os=ios27"
// (scripts/package-boot.py --default-os). Read only; anything else or any error means 0 (iOS 26 stays the default).
UINT8 B2lBootDefaultOs(VOID);
#endif
