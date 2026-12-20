/*
 * The Galaxy S10's (Exynos 9820) USB device controller for HakiOS's loader: the polled USB device protocol it looks for
 * (HAKIOS_USB_DEVICE_GUID, arch/arm64/boot/efi.h; Qualcomm's EFI_USB_DEVICE_PROTOCOL's shape), so that its fastboot
 * server runs under the S10's Mu. Ported from our iOS kernel's S10 driver (beyond2lte-ios drivers/usb:
 * b2l_exynos9820_usb.c for the PHY, redwood_dwc3.c for the DWC3), which brings the link up on this phone.
 *
 * High speed only, one bulk pair (EP1 OUT/IN, as the loader's descriptors say). Endpoint 0 is answered here: the
 * loader gives its descriptors to start_ex. The loader posts a transfer with send(), then polls handle_event() until
 * that endpoint's transfer finishes; a state change ("connected" once the host has chosen configuration 1,
 * "disconnected" on a bus reset or unplug) is reported the same way.
 */
#include <Uefi.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Guid/EventGroup.h>

/* ---- the SoC (b2l_soc.h, b2l_exynos9820_usb.c) ---- */
#define PMU_PA                  0x15860000ULL
#define PMU_FSYS0A_STATUS       0x2204u
#define PMU_USBDRD_PHY_CTRL     0x072Cu
#define CMU_FSYS0A_PA           0x10A00000ULL
#define USBCON_PA               0x10B00000ULL
#define DWC3_PA                 0x10C00000ULL

#define LINK_CTRL               0x04u
#define LINK_PORT               0x08u
#define CLKRST                  0x20u
#define COMBO_PMA_CTRL          0x48u
#define UTMI                    0x50u
#define HSP                     0x54u
#define HSP_TEST                0x5Cu
#define CTRL_VER                0x00u

/* ---- DWC3 (redwood_dwc3.c, from the BSP's dwc3/core.h) ---- */
#define GSBUSCFG0               0xc100u
#define GSBUSCFG1               0xc104u
#define GCTL                    0xc110u
#define GSNPSID                 0xc120u
#define GUCTL                   0xc12cu
#define GUSB2PHYCFG             0xc200u
#define GUSB3PIPECTL            0xc2c0u
#define GEVNTADRLO              0xc400u
#define GEVNTADRHI              0xc404u
#define GEVNTSIZ                0xc408u
#define GEVNTCOUNT              0xc40cu
#define DCFG                    0xc700u
#define DCTL                    0xc704u
#define DEVTEN                  0xc708u
#define DSTS                    0xc70cu
#define DALEPENA                0xc720u
#define DEP_BASE(n)             (0xc800u + (n) * 0x10u)
#define DCTL_RUN_STOP           (1u << 31)
#define DCTL_CSFTRST            (1u << 30)
#define DSTS_DEVCTRLHLT         (1u << 22)
#define DEPCMD_CMDACT           (1u << 10)
#define DEPCMD_HIPRI_FORCERM    (1u << 11)
#define CMD_SETEPCONFIG         0x01u
#define CMD_SETTRANSFRESOURCE   0x02u
#define CMD_SETSTALL            0x04u
#define CMD_CLEARSTALL          0x05u
#define CMD_STARTTRANSFER       0x06u
#define CMD_ENDTRANSFER         0x08u
#define CMD_DEPSTARTCFG         0x09u
#define TRB_HWO                 (1u << 0)
#define TRB_LST                 (1u << 1)
#define TRB_ISP_IMI             (1u << 10)
#define TRB_IOC                 (1u << 11)
#define TRBCTL_NORMAL           (1u << 4)
#define TRBCTL_SETUP            (2u << 4)
#define TRBCTL_STATUS2          (3u << 4)
#define TRBCTL_STATUS3          (4u << 4)
#define TRBCTL_DATA             (5u << 4)

#define NPEPS                   4               /* ep0 OUT, ep0 IN, EP1 OUT, EP1 IN */
#define PEP_OUT                 2
#define PEP_IN                  3
#define EP0_MPS                 64
#define BULK_MPS                512
#define EVT_SIZE                4096u
#define DMA_PAGES               3               /* events, TRBs (one per cache line), ep0's buffer */
#define TRB_OFF(p)              (0x1000u + (p) * 64u)
#define EP0_OFF                 0x2000u

/* ---- the protocol (arch/arm64/boot/efi.h) ---- */
#define HAKIOS_USB_DEVICE_GUID  { 0x0ebd8a1f, 0x88b5, 0x4b1e, { 0xa6, 0x59, 0x8d, 0x79, 0xf2, 0x94, 0x2b, 0x31 } }
enum { EvNone, EvStateChange, EvTransfer };
enum { XferActive, XferOk, XferCancelled, XferError };
enum { StateConnected, StateDisconnected };

typedef union {
  UINT32 DeviceState;
  struct { UINT32 Status; UINT8 Endpoint; UINT64 Bytes; VOID *Buffer; } Transfer;
  UINT64 Raw[8];
} USB_EVENT_DATA;

typedef struct {
  CONST UINT8 *Device, **Configs, *SsDevice, **SsConfigs, *Qualifier, *Bos;
  UINT8 StringCount;
  CONST UINT8 **Strings;
} USB_DESCRIPTORS;

typedef struct {
  UINT64 Revision;
  VOID *Start;
  EFI_STATUS (EFIAPI *Send)(UINT8 Endpoint, UINT64 Size, VOID *Buffer);
  EFI_STATUS (EFIAPI *HandleEvent)(UINT32 *Event, UINT64 *Size, USB_EVENT_DATA *Data);
  EFI_STATUS (EFIAPI *AllocateTransferBuffer)(UINT64 Size, VOID **Buffer);
  EFI_STATUS (EFIAPI *FreeTransferBuffer)(VOID *Buffer);
  EFI_STATUS (EFIAPI *Stop)(VOID);
  EFI_STATUS (EFIAPI *AbortXfer)(UINT8 Endpoint);
  EFI_STATUS (EFIAPI *SetEndpointStallState)(UINT8 Endpoint, UINT8 State);
  EFI_STATUS (EFIAPI *StartEx)(USB_DESCRIPTORS *Set);
} USB_DEVICE_PROTOCOL;

typedef struct { UINT32 Bpl, Bph, Size, Ctrl; } TRB;

STATIC UINTN mPmu = PMU_PA, mUsbcon = USBCON_PA, mRegs = DWC3_PA;
STATIC UINT8 *mDma;
STATIC USB_DESCRIPTORS mSet;
STATIC BOOLEAN mRunning, mConfigured;
/* when the device last went on the bus or was reset: not configured 3 s after it, UsbHandleEvent reconnects */
STATIC UINT64  mRunSince;
STATIC UINT64 Ticks (VOID);
STATIC UINT32 mEvPos;
STATIC struct { BOOLEAN Active; UINT32 Rsc, Len; VOID *Buffer; } mPep[NPEPS];
enum { EP0_SETUP, EP0_DATA, EP0_STATUS_WAIT, EP0_STATUS };
STATIC INT32 mEp0State, mEp0StatusPep, mEp0NotReadyPep;
STATIC BOOLEAN mEp0Three, mEp0In;
STATIC UINT8 mPendingAddress;
STATIC struct { UINT32 Event; USB_EVENT_DATA Data; } mQueue[8];
STATIC UINT32 mQHead, mQTail;
STATIC struct { VOID *Buffer; UINTN Pages; } mBuffers[8];

STATIC UINT32 Rd (UINT32 Off) { return MmioRead32 (mRegs + Off); }
STATIC VOID Wr (UINT32 Off, UINT32 V) { MmioWrite32 (mRegs + Off, V); __asm__ volatile ("dsb sy" ::: "memory"); }

STATIC UINT32
Change (UINT32 Off, UINT32 Set, UINT32 Clear)
{
  MmioWrite32 (mUsbcon + Off, (MmioRead32 (mUsbcon + Off) & ~Clear) | Set);
  __asm__ volatile ("dsb sy" ::: "memory");
  return MmioRead32 (mUsbcon + Off);
}

STATIC VOID
Queue (UINT32 Event, CONST USB_EVENT_DATA *Data)
{
  if (mQHead - mQTail < ARRAY_SIZE (mQueue)) {
    mQueue[mQHead % ARRAY_SIZE (mQueue)].Event = Event;
    mQueue[mQHead % ARRAY_SIZE (mQueue)].Data = *Data;
    mQHead++;
  }
}

STATIC VOID
QueueState (UINT32 State)
{
  USB_EVENT_DATA D;

  ZeroMem (&D, sizeof (D));
  D.DeviceState = State;
  Queue (EvStateChange, &D);
}

/* the regions this driver reaches that Mu's memory map leaves out, mapped uncached */
STATIC EFI_STATUS
MapIo (UINT64 Base, UINT64 Size)
{
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR D;

  if (EFI_ERROR (gDS->GetMemorySpaceDescriptor (Base, &D)) || D.GcdMemoryType == EfiGcdMemoryTypeNonExistent) {
    EFI_STATUS S = gDS->AddMemorySpace (EfiGcdMemoryTypeMemoryMappedIo, Base, Size, EFI_MEMORY_UC | EFI_MEMORY_RUNTIME);
    if (EFI_ERROR (S)) {
      return S;
    }
  }
  return gDS->SetMemorySpaceAttributes (Base, Size, EFI_MEMORY_UC);
}

/*
 * A trace of what the controller and the host did, as text, into the last 4 KB of Samsung's log_kernel
 * (0xfd910000, 2 MB): S-Boot keeps it over a reset and TWRP shows it at the end of /proc/last_kmsg.
 * shortcut: debugging aid for the S10's first USB runs, drop once bulk transfers are known to work.
 */
#define TRACE_PA    (0xfd910000ull + 0x1ff000ull)
#define TRACE_SIZE  0x1000u
STATIC UINTN mTraceAt;
STATIC BOOLEAN mTraceOn;

STATIC CHAR16 mTrLine[80];
STATIC UINTN mTrCol, mTrLines;

STATIC VOID
TrPut (CHAR8 C)
{
  if (mTraceOn && mTraceAt < TRACE_SIZE - 1) {
    MmioWrite8 (TRACE_PA + mTraceAt++, (UINT8)C);
  }
  /* and on the screen, through Mu's console: the first 200 lines (a photo of it is the trace) */
  if (C != '\n' && mTrCol < ARRAY_SIZE (mTrLine) - 3) {
    mTrLine[mTrCol++] = (CHAR16)C;
  } else if (C == '\n') {
    mTrLine[mTrCol++] = L'\r';
    mTrLine[mTrCol++] = L'\n';
    mTrLine[mTrCol] = 0;
    if (mTrLines++ < 200 && gST != NULL && gST->ConOut != NULL) {
      gST->ConOut->OutputString (gST->ConOut, mTrLine);
    }
    mTrCol = 0;
  }
}

STATIC VOID
Tr (CONST CHAR8 *Text, UINT64 A, UINT64 B)
{
  for (; *Text; Text++) {
    TrPut (*Text);
  }
  for (UINT64 V = A, K = 0; K < 2; V = B, K++) {
    TrPut (' ');
    for (INT32 Sh = 28; Sh >= 0; Sh -= 4) {
      TrPut ("0123456789abcdef"[(V >> Sh) & 0xf]);
    }
  }
  TrPut ('\n');
}

STATIC VOID
TrInit (VOID)
{
  mTraceOn = !EFI_ERROR (MapIo (TRACE_PA, TRACE_SIZE));
  for (UINTN I = 0; mTraceOn && I < TRACE_SIZE; I++) {
    MmioWrite8 (TRACE_PA + I, 0);
  }
  mTraceAt = 0;
  Tr ("B2LUSBTRACE", 0, 0);
}

/* ---- the PHY (b2l_exynos9820_usb.c e9820_phy_on: phy_exynos_usb_v3p1_enable's order, high speed only) ---- */
STATIC EFI_STATUS
PhyOn (VOID)
{
  UINT32 Ver;

  if (!(MmioRead32 (mPmu + PMU_FSYS0A_STATUS) & 1)) {
    DEBUG ((DEBUG_ERROR, "B2LUsb: FSYS0A powered off\n"));
    return EFI_NOT_READY;
  }
  MmioOr32 (mPmu + PMU_USBDRD_PHY_CTRL, 1);           /* isolation off */
  gBS->Stall (10);
  Ver = MmioRead32 (mUsbcon + CTRL_VER);
  if (Ver == 0 || Ver == 0xffffffffu) {
    return EFI_DEVICE_ERROR;
  }
  Change (LINK_CTRL, (1u << 11) | (1u << 10) | (1u << 9) | (1u << 12), 1u << 8);   /* Q-channel, FORCE_QACT off */
  gBS->Stall (500);
  Change (LINK_CTRL, 1u << 8, 0);                                                  /* FORCE_QACT */
  gBS->Stall (500);
  Change (CLKRST, (1u << 13) | (1u << 12) | (1u << 3) | (1u << 2), 0);             /* PHY resets asserted */
  Change (UTMI, 0, (1u << 1) | (1u << 0) | (1u << 3) | (1u << 2));                 /* out of suspend, no pull-downs */
  Change (HSP, (1u << 9) | (1u << 8), 0);                                          /* UTMI suspend, common on */
  gBS->Stall (100);
  Change (LINK_CTRL, 0xFu << 4, 0);                                                /* bus filter bypass */
  Change (UTMI, (1u << 4) | (1u << 5), 0);                                         /* VBUS, BVALID forced */
  Change (HSP, (1u << 13) | (1u << 12), 0);                                        /* VBUS valid external */
  Change (HSP_TEST, 0, 1u << 24);                                                  /* SIDDQ off: powered */
  gBS->Stall (10);
  Change (CLKRST, 1u << 12, (1u << 13) | (1u << 3) | (1u << 1));                   /* resets let go */
  gBS->Stall (75);
  Change (LINK_CTRL, (1u << 16) | (1u << 18), 1u << 17);                           /* PIPE3 forced idle */
  Change (COMBO_PMA_CTRL, 1u << 4, 0);                                             /* PMA low power */
  Change (LINK_PORT, (1u << 3) | (1u << 2), 0);                                    /* OCD selects */
  return EFI_SUCCESS;
}

/* ---- endpoint commands ---- */
STATIC EFI_STATUS
DepCmd (INT32 P, UINT32 Cmd, UINT32 P0, UINT32 P1, UINT32 *Out)
{
  UINT32 Base = DEP_BASE ((UINT32)P), V = 0;

  Wr (Base + 0x00, 0);
  Wr (Base + 0x04, P1);
  Wr (Base + 0x08, P0);
  Wr (Base + 0x0c, Cmd | DEPCMD_CMDACT);
  for (UINTN Us = 0; Us < 5000; Us++) {
    V = Rd (Base + 0x0c);
    if (!(V & DEPCMD_CMDACT)) {
      if (Out != NULL) {
        *Out = V;
      }
      return ((V >> 12) & 0xf) ? EFI_DEVICE_ERROR : EFI_SUCCESS;
    }
    gBS->Stall (1);
  }
  return EFI_TIMEOUT;
}

STATIC volatile TRB *TrbOf (INT32 P) { return (volatile TRB *)(mDma + TRB_OFF (P)); }

STATIC VOID Flush (CONST VOID *A, UINTN N) { WriteBackInvalidateDataCacheRange ((VOID *)A, N); }

STATIC EFI_STATUS
StartXfer (INT32 P, UINT64 Pa, UINT32 Len, UINT32 TrbCtl)
{
  volatile TRB *T = TrbOf (P);
  UINT64 Tp = (UINT64)(UINTN)T;
  UINT32 V = 0;

  T->Bpl = (UINT32)Pa;
  T->Bph = (UINT32)(Pa >> 32);
  T->Size = Len & 0x00ffffffu;
  T->Ctrl = TrbCtl | TRB_LST | TRB_IOC | TRB_ISP_IMI | TRB_HWO;
  Flush ((VOID *)T, 64);
  if (EFI_ERROR (DepCmd (P, CMD_STARTTRANSFER, (UINT32)(Tp >> 32), (UINT32)Tp, &V))) {
    return EFI_DEVICE_ERROR;
  }
  mPep[P].Active = TRUE;
  mPep[P].Rsc = (V >> 16) & 0x7f;
  if (P >= PEP_OUT) {
    Tr ("xfer", ((UINT64)P << 24) | Len, Pa);
  }
  mPep[P].Len = Len;
  return EFI_SUCCESS;
}

STATIC VOID
EndXfer (INT32 P)
{
  if (mPep[P].Active) {
    DepCmd (P, CMD_ENDTRANSFER | DEPCMD_HIPRI_FORCERM | (mPep[P].Rsc << 16), 0, 0, NULL);
    gBS->Stall (100);
    mPep[P].Active = FALSE;
  }
}

STATIC EFI_STATUS
EpConfig (INT32 P, UINT32 Type, UINT32 Mps, UINT32 Action)
{
  UINT32 P0 = ((Type & 3) << 1) | ((Mps & 0x7ff) << 3) | Action;
  UINT32 P1 = (1u << 8) | (((UINT32)P & 0x1f) << 25);   /* XferComplete */

  if (P & 1) {
    P0 |= ((UINT32)P >> 1) << 17;                       /* the IN FIFO */
  }
  P1 |= Type == 0 ? (1u << 10) : (1u << 9);             /* ep0: XferNotReady; bulk: XferInProgress */
  return DepCmd (P, CMD_SETEPCONFIG, P0, P1, NULL);
}

/* ---- endpoint 0 ---- */
STATIC VOID
Ep0SetupStart (VOID)
{
  mEp0State = EP0_SETUP;
  mEp0StatusPep = mEp0NotReadyPep = -1;
  Flush (mDma + EP0_OFF, 512);
  StartXfer (0, (UINTN)mDma + EP0_OFF, 8, TRBCTL_SETUP);
}

STATIC VOID
Ep0Stall (VOID)
{
  DepCmd (0, CMD_SETSTALL, 0, 0, NULL);
  Ep0SetupStart ();
}

STATIC VOID
Ep0TryStatus (VOID)
{
  if (mEp0State == EP0_STATUS_WAIT && mEp0NotReadyPep == mEp0StatusPep) {
    mEp0State = EP0_STATUS;
    if (EFI_ERROR (StartXfer (mEp0StatusPep, (UINTN)mDma + EP0_OFF, 0, mEp0Three ? TRBCTL_STATUS3 : TRBCTL_STATUS2))) {
      Ep0Stall ();
    }
  }
}

STATIC VOID
BulkDown (VOID)
{
  for (INT32 P = PEP_OUT; P <= PEP_IN; P++) {
    if (mPep[P].Active) {
      USB_EVENT_DATA D;

      EndXfer (P);
      ZeroMem (&D, sizeof (D));
      D.Transfer.Status = XferCancelled;
      D.Transfer.Endpoint = P == PEP_IN ? 0x81 : 0x01;
      D.Transfer.Buffer = mPep[P].Buffer;
      Queue (EvTransfer, &D);
    }
  }
  Wr (DALEPENA, Rd (DALEPENA) & ~((1u << PEP_OUT) | (1u << PEP_IN)));
  if (mConfigured) {
    mConfigured = FALSE;
    QueueState (StateDisconnected);
  }
}

STATIC VOID
SetConfig (UINT8 Value)
{
  BulkDown ();
  if (Value == 1 && !EFI_ERROR (EpConfig (PEP_OUT, 2, BULK_MPS, 0)) && !EFI_ERROR (EpConfig (PEP_IN, 2, BULK_MPS, 0))) {
    Wr (DALEPENA, Rd (DALEPENA) | (1u << PEP_OUT) | (1u << PEP_IN));
    mConfigured = TRUE;
    QueueState (StateConnected);
  }
}

/* a standard request: the answer's bytes in *Data (IN), or NULL and 0 for a status stage; FALSE: stall */
STATIC BOOLEAN
Setup (CONST UINT8 *S, CONST UINT8 **Data, UINT16 *Len)
{
  STATIC UINT8 Two[2];
  UINT8 Type = S[0], Req = S[1], Lo = S[2], Hi = S[3];
  UINT16 Index = S[4] | (S[5] << 8);
  CONST UINT8 *D = NULL;
  UINT16 N = 0;

  Tr ("setup", ((UINT64)Type << 24) | ((UINT64)Req << 16) | ((UINT64)Hi << 8) | Lo, ((UINT64)Index << 16) | (S[6] | (S[7] << 8)));

  *Data = NULL;
  *Len = 0;
  if ((Type & 0x60) != 0) {
    return FALSE;                                       /* no class or vendor requests */
  }
  switch (Req) {
  case 6:                                               /* GET_DESCRIPTOR */
    if (Hi == 1) {
      D = mSet.Device; N = D[0];
    } else if (Hi == 2 && Lo == 0) {
      D = mSet.Configs[0]; N = D[2] | (D[3] << 8);
    } else if (Hi == 3 && Lo < mSet.StringCount) {
      D = mSet.Strings[Lo]; N = D[0];
    } else if (Hi == 6 && mSet.Qualifier != NULL) {
      D = mSet.Qualifier; N = D[0];
    } else if (Hi == 15 && mSet.Bos != NULL) {
      D = mSet.Bos; N = D[2] | (D[3] << 8);
    } else {
      return FALSE;
    }
    break;
  case 5:                                               /* SET_ADDRESS: set before the status stage */
    mPendingAddress = Lo & 0x7f;
    Wr (DCFG, (Rd (DCFG) & ~(0x7fu << 3)) | ((UINT32)mPendingAddress << 3));
    return TRUE;
  case 9:                                               /* SET_CONFIGURATION */
    SetConfig (Lo);
    return Lo <= 1;
  case 8:                                               /* GET_CONFIGURATION */
    Two[0] = mConfigured ? 1 : 0; D = Two; N = 1;
    break;
  case 0:                                               /* GET_STATUS: self-powered 0, no remote wakeup, not halted */
    Two[0] = Two[1] = 0; D = Two; N = 2;
    break;
  case 1:                                               /* CLEAR_FEATURE (ENDPOINT_HALT) */
  case 3:                                               /* SET_FEATURE */
    if ((Type & 0x1f) == 2 && (Index & 0x7f) == 1) {
      INT32 P = (Index & 0x80) ? PEP_IN : PEP_OUT;
      EndXfer (P);
      DepCmd (P, Req == 1 ? CMD_CLEARSTALL : CMD_SETSTALL, 0, 0, NULL);
    }
    return TRUE;
  case 11:                                              /* SET_INTERFACE: alternate 0 only */
    return Lo == 0;
  default:
    return FALSE;
  }
  *Data = D;
  *Len = MIN (N, (UINT16)(S[6] | (S[7] << 8)));
  return TRUE;
}

STATIC VOID
Ep0Complete (VOID)
{
  CONST UINT8 *Data;
  UINT16 Len;
  UINT8 Pkt[8];

  switch (mEp0State) {
  case EP0_SETUP:
    InvalidateDataCacheRange (mDma + EP0_OFF, 64);
    CopyMem (Pkt, mDma + EP0_OFF, 8);
    if (!Setup (Pkt, &Data, &Len)) {
      Ep0Stall ();
      break;
    }
    if (Pkt[0] & 0x80 && Data != NULL) {
      CopyMem (mDma + EP0_OFF, Data, Len);
      Flush (mDma + EP0_OFF, 512);
      mEp0In = mEp0Three = TRUE;
      mEp0State = EP0_DATA;
      if (EFI_ERROR (StartXfer (1, (UINTN)mDma + EP0_OFF, Len, TRBCTL_DATA))) {
        Ep0Stall ();
      }
    } else if (!(Pkt[0] & 0x80) && (Pkt[6] | Pkt[7])) {
      Ep0Stall ();                                      /* no request here takes data from the host */
    } else {
      mEp0Three = FALSE;
      mEp0StatusPep = 1;
      mEp0State = EP0_STATUS_WAIT;
      Ep0TryStatus ();
    }
    break;
  case EP0_DATA:
    Flush ((VOID *)TrbOf (1), 64);
    if (((TrbOf (1)->Size >> 28) & 0xf) == 2) {          /* SETUP_PENDING */
      Ep0SetupStart ();
      break;
    }
    mEp0StatusPep = 0;
    mEp0State = EP0_STATUS_WAIT;
    Ep0TryStatus ();
    break;
  case EP0_STATUS:
    Ep0SetupStart ();
    break;
  }
}

STATIC VOID
BulkComplete (INT32 P)
{
  volatile TRB *T = TrbOf (P);
  USB_EVENT_DATA D;
  UINT32 Left;

  Flush ((VOID *)T, 64);
  Left = T->Size & 0x00ffffffu;
  Tr ("done", ((UINT64)P << 24) | Left, T->Ctrl);
  ZeroMem (&D, sizeof (D));
  D.Transfer.Status = XferOk;
  D.Transfer.Endpoint = P == PEP_IN ? 0x81 : 0x01;
  D.Transfer.Bytes = mPep[P].Len > Left ? mPep[P].Len - Left : 0;
  D.Transfer.Buffer = mPep[P].Buffer;
  if (P == PEP_OUT) {
    InvalidateDataCacheRange (mPep[P].Buffer, mPep[P].Len);
  }
  Queue (EvTransfer, &D);
}

STATIC VOID
OnReset (VOID)
{
  mRunSince = Ticks ();
  BulkDown ();
  for (INT32 P = PEP_OUT; P <= PEP_IN; P++) {
    DepCmd (P, CMD_CLEARSTALL, 0, 0, NULL);
  }
  Wr (DCFG, Rd (DCFG) & ~(0x7fu << 3));
  if (mEp0State != EP0_SETUP) {
    EndXfer (0);
    EndXfer (1);
    Ep0SetupStart ();
  }
}

STATIC VOID
Poll (VOID)
{
  UINT32 Count = Rd (GEVNTCOUNT) & 0xfffc;

  while (Count >= 4) {
    UINT32 Ev;

    InvalidateDataCacheRange (mDma + mEvPos, 4);
    Ev = *(volatile UINT32 *)(mDma + mEvPos);
    mEvPos = (mEvPos + 4) % EVT_SIZE;
    Count -= 4;
    Tr ("ev", Ev, Rd (DSTS));
    if (!(Ev & 1)) {
      INT32 P = (INT32)((Ev >> 1) & 0x1f);
      UINT32 Type = (Ev >> 6) & 0xf, Status = (Ev >> 12) & 0xf;

      if (P < NPEPS && Type == 1) {                      /* XferComplete */
        mPep[P].Active = FALSE;
        if (P <= 1) {
          Ep0Complete ();
        } else {
          BulkComplete (P);
        }
      } else if (P <= 1 && Type == 3 && (Status & 3) == 2) {   /* XferNotReady, status stage */
        mEp0NotReadyPep = P;
        Ep0TryStatus ();
      }
    } else if (((Ev >> 1) & 0x7f) == 0) {
      switch ((Ev >> 8) & 0xf) {
      case 0:                                           /* disconnect */
        BulkDown ();
        break;
      case 1:                                           /* bus reset */
        OnReset ();
        break;
      case 2:                                           /* connect done: ep0 at 64 bytes */
        EpConfig (0, 0, EP0_MPS, 2u << 30);
        EpConfig (1, 0, EP0_MPS, 2u << 30);
        break;
      }
    }
    Wr (GEVNTCOUNT, 4);
  }
}

STATIC VOID
StopController (VOID)
{
  Wr (DCTL, Rd (DCTL) & ~DCTL_RUN_STOP);
  for (UINTN I = 0; I < 100 && !(Rd (DSTS) & DSTS_DEVCTRLHLT); I++) {
    UINT32 Pending = Rd (GEVNTCOUNT) & 0xfffc;
    if (Pending != 0) {
      Wr (GEVNTCOUNT, Pending);
      mEvPos = (mEvPos + Pending) % EVT_SIZE;
    }
    gBS->Stall (1000);
  }
  Wr (GEVNTSIZ, Rd (GEVNTSIZ) | (1u << 31));
}

/* redwood_dwc3.c core_init and run, high speed, with the boot's 8-bit UTMI kept (exynos9820's glue) */
STATIC EFI_STATUS
CoreInit (VOID)
{
  UINT32 Id = Rd (GSNPSID), V;
  UINTN Us;

  if ((Id & 0xffff0000u) != 0x55330000u && (Id & 0xffff0000u) != 0x33310000u) {
    return EFI_UNSUPPORTED;
  }
  Wr (DCTL, DCTL_CSFTRST);
  for (Us = 0; Us < 500000 && (Rd (DCTL) & DCTL_CSFTRST); Us += 10) {
    gBS->Stall (10);
  }
  if (Rd (DCTL) & DCTL_CSFTRST) {
    return EFI_TIMEOUT;
  }
  Wr (GUSB2PHYCFG, Rd (GUSB2PHYCFG) & ~((1u << 30) | (1u << 8) | (1u << 6)));
  Wr (GUSB3PIPECTL, Rd (GUSB3PIPECTL) | (1u << 17));
  Wr (GCTL, (Rd (GCTL) & ~((3u << 4) | (3u << 12))) | (2u << 12) | (1u << 10));
  V = Rd (GSBUSCFG0) | (1u << 0) | (1u << 3);
  if ((Id & 0xffff0000u) == 0x33310000u || Id >= 0x5533220au) {
    V |= (2u << 16) | (2u << 20) | (2u << 24) | (2u << 28);
  }
  Wr (GSBUSCFG0, V);
  Wr (GSBUSCFG1, Rd (GSBUSCFG1) | (3u << 8));
  Wr (GUCTL, Rd (GUCTL) | (1u << 14));
  mEvPos = 0;
  Wr (GEVNTADRLO, (UINT32)(UINTN)mDma);
  Wr (GEVNTADRHI, (UINT32)((UINT64)(UINTN)mDma >> 32));
  Wr (GEVNTSIZ, EVT_SIZE);
  Wr (GEVNTCOUNT, 0);
  Wr (DCFG, Rd (DCFG) & ~(7u | (0x7fu << 3) | (1u << 22)));     /* high speed, address 0, no LPM */
  Wr (DEVTEN, 0xf);
  if (EFI_ERROR (DepCmd (0, CMD_DEPSTARTCFG, 0, 0, NULL))) {
    return EFI_DEVICE_ERROR;
  }
  for (INT32 P = 0; P < NPEPS; P++) {
    if (EFI_ERROR (DepCmd (P, CMD_SETTRANSFRESOURCE, 1, 0, NULL))) {
      return EFI_DEVICE_ERROR;
    }
  }
  if (EFI_ERROR (EpConfig (0, 0, EP0_MPS, 0)) || EFI_ERROR (EpConfig (1, 0, EP0_MPS, 0))) {
    return EFI_DEVICE_ERROR;
  }
  Wr (DALEPENA, 3);
  Ep0SetupStart ();
  Wr (DCTL, (Rd (DCTL) & ~((1u << 19) | (0xfu << 9))) | DCTL_RUN_STOP);
  for (UINTN I = 0; I < 100; I++) {
    if (!(Rd (DSTS) & DSTS_DEVCTRLHLT)) {
      return EFI_SUCCESS;
    }
    gBS->Stall (1000);
  }
  return EFI_TIMEOUT;
}

STATIC VOID *
AllocatePagesBelow4G (VOID)
{
  EFI_PHYSICAL_ADDRESS A = 0xFFFFFFFF;

  return EFI_ERROR (gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, DMA_PAGES, &A)) ? NULL : (VOID *)(UINTN)A;
}

STATIC UINT64
Ticks (VOID)
{
  UINT64 V;

  __asm__ volatile ("isb; mrs %0, cntpct_el0" : "=r" (V));
  return V;
}

STATIC UINT64
TickRate (VOID)
{
  UINT64 V;

  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (V));
  return V != 0 ? V : 26000000;
}

/* ---- the protocol ---- */
STATIC EFI_STATUS EFIAPI
UsbStartEx (USB_DESCRIPTORS *Set)
{
  EFI_STATUS S;

  if (Set == NULL || Set->Device == NULL || Set->Configs == NULL || Set->Configs[0] == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  mSet = *Set;
  if (mRunning) {
    return EFI_SUCCESS;
  }
  if (mDma == NULL) {
    mDma = AllocatePagesBelow4G ();
  }
  if (mDma == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  if (Rd (DCTL) & DCTL_RUN_STOP) {
    StopController ();
  }
  /* the cable may be in from the start: off the bus long enough for the host to see a detach first */
  Wr (DCTL, Rd (DCTL) & ~DCTL_RUN_STOP);
  gBS->Stall (300000);
  S = PhyOn ();
  if (!EFI_ERROR (S)) {
    ZeroMem (mDma, DMA_PAGES * EFI_PAGE_SIZE);
    Flush (mDma, DMA_PAGES * EFI_PAGE_SIZE);
    mQHead = mQTail = 0;
    mConfigured = FALSE;
    S = CoreInit ();
  }
  DEBUG ((DEBUG_INFO, "B2LUsb: start: %r\n", S));
  Tr ("start", S, Rd (DSTS));
  mRunning = !EFI_ERROR (S);
  mRunSince = Ticks ();
  return S;
}

STATIC EFI_STATUS EFIAPI
UsbSend (UINT8 Endpoint, UINT64 Size, VOID *Buffer)
{
  INT32 P = Endpoint == 0x81 ? PEP_IN : Endpoint == 0x01 ? PEP_OUT : -1;
  UINT32 Len = (UINT32)Size;

  if (!mRunning || P < 0 || Buffer == NULL || Size > 0x00ffffffu) {
    return EFI_INVALID_PARAMETER;
  }
  if (!mConfigured || mPep[P].Active) {
    return EFI_NOT_READY;
  }
  if (P == PEP_OUT) {
    Len = (Len + BULK_MPS - 1) & ~(BULK_MPS - 1);         /* an OUT transfer takes whole packets */
  }
  Flush (Buffer, Len);
  mPep[P].Buffer = Buffer;
  return StartXfer (P, (UINTN)Buffer, Len, TRBCTL_NORMAL);
}

STATIC EFI_STATUS EFIAPI
UsbHandleEvent (UINT32 *Event, UINT64 *Size, USB_EVENT_DATA *Data)
{
  if (Event == NULL || Data == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  if (mRunning) {
    Poll ();
    if (!mConfigured && Ticks () - mRunSince > 3 * TickRate ()) {
      Tr ("reconnect", Rd (DSTS), Rd (DCTL));
      /* not configured 3 s after going on the bus: the host missed the attach (cable in from the start); again */
      Wr (DCTL, Rd (DCTL) & ~DCTL_RUN_STOP);
      gBS->Stall (300000);
      Wr (DCTL, Rd (DCTL) | DCTL_RUN_STOP);
      mRunSince = Ticks ();
    }
  }
  if (mQTail == mQHead) {
    *Event = EvNone;
    return EFI_SUCCESS;
  }
  *Event = mQueue[mQTail % ARRAY_SIZE (mQueue)].Event;
  *Data = mQueue[mQTail % ARRAY_SIZE (mQueue)].Data;
  if (Size != NULL) {
    *Size = sizeof (*Data);
  }
  mQTail++;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
UsbAllocateTransferBuffer (UINT64 Size, VOID **Buffer)
{
  for (UINTN I = 0; I < ARRAY_SIZE (mBuffers); I++) {
    if (mBuffers[I].Buffer == NULL) {
      EFI_PHYSICAL_ADDRESS A = 0xFFFFFFFF;
      UINTN Pages = EFI_SIZE_TO_PAGES (Size);
      EFI_STATUS S = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, Pages, &A);

      if (EFI_ERROR (S)) {
        return S;
      }
      mBuffers[I].Buffer = *Buffer = (VOID *)(UINTN)A;
      mBuffers[I].Pages = Pages;
      return EFI_SUCCESS;
    }
  }
  return EFI_OUT_OF_RESOURCES;
}

STATIC EFI_STATUS EFIAPI
UsbFreeTransferBuffer (VOID *Buffer)
{
  for (UINTN I = 0; I < ARRAY_SIZE (mBuffers); I++) {
    if (Buffer != NULL && mBuffers[I].Buffer == Buffer) {
      gBS->FreePages ((UINTN)Buffer, mBuffers[I].Pages);
      mBuffers[I].Buffer = NULL;
      return EFI_SUCCESS;
    }
  }
  return EFI_INVALID_PARAMETER;
}

STATIC EFI_STATUS EFIAPI
UsbStop (VOID)
{
  if (mRunning) {
    BulkDown ();
    StopController ();
    mRunning = FALSE;
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
UsbAbortXfer (UINT8 Endpoint)
{
  INT32 P = Endpoint == 0x81 ? PEP_IN : Endpoint == 0x01 ? PEP_OUT : -1;

  if (!mRunning || P < 0) {
    return EFI_INVALID_PARAMETER;
  }
  EndXfer (P);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
UsbSetEndpointStallState (UINT8 Endpoint, UINT8 State)
{
  INT32 P = Endpoint == 0x81 ? PEP_IN : Endpoint == 0x01 ? PEP_OUT : -1;

  if (!mRunning || P < 0) {
    return EFI_INVALID_PARAMETER;
  }
  EndXfer (P);
  return DepCmd (P, State ? CMD_SETSTALL : CMD_CLEARSTALL, 0, 0, NULL);
}

STATIC EFI_STATUS EFIAPI
UsbStart (VOID)
{
  return EFI_UNSUPPORTED;                               /* (start_ex only: the loader gives its descriptors) */
}

STATIC USB_DEVICE_PROTOCOL mProtocol = {
  0x00010001, (VOID *)UsbStart, UsbSend, UsbHandleEvent, UsbAllocateTransferBuffer, UsbFreeTransferBuffer,
  UsbStop, UsbAbortXfer, UsbSetEndpointStallState, UsbStartEx
};

/* the pull-up off before an OS takes the memory the controller writes events into */
STATIC VOID EFIAPI
OnExitBootServices (EFI_EVENT Event, VOID *Context)
{
  UsbStop ();
}

EFI_STATUS EFIAPI
B2LUsbDeviceEntry (IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  STATIC EFI_GUID Guid = HAKIOS_USB_DEVICE_GUID;
  EFI_HANDLE Handle = NULL;
  EFI_EVENT Exit;
  EFI_STATUS S;

  TrInit ();
  S = MapIo (CMU_FSYS0A_PA, 0x10000);
  if (!EFI_ERROR (S)) {
    S = MapIo (USBCON_PA, 0x10000);
  }
  if (!EFI_ERROR (S)) {
    S = MapIo (DWC3_PA, 0x100000);
  }
  if (EFI_ERROR (S)) {
    DEBUG ((DEBUG_ERROR, "B2LUsb: the USB blocks could not be mapped: %r\n", S));
    return S;
  }
  gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, OnExitBootServices, NULL, &gEfiEventExitBootServicesGuid, &Exit);
  return gBS->InstallMultipleProtocolInterfaces (&Handle, &Guid, &mProtocol, NULL);
}
