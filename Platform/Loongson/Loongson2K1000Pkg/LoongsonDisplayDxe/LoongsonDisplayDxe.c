/** @file
  Loongson 2K1000LA display (DC + SII9022A HDMI) GOP driver.

  Brings up the on-chip display controller (DC0 -> DVO0 -> SII9022A HDMI
  transmitter on the Education Pi's I2C0 bus) at 1024x768-32@60, allocates a
  framebuffer, publishes EFI_GRAPHICS_OUTPUT_PROTOCOL and paints the
  platform boot logo so the panel/HDMI shows output from firmware on.

  Register programming ported from Loongson PMON (Targets/ls2k/dev/dc.c,
  dev/9022a.c, dev/i2c.c, BSD licensed).

  Copyright (c) 2026, Loongson2K1000LA EDK2 port contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/LoongsonBootLog.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/Loongson2K1000.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/PciLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#include <IndustryStandard/Pci22.h>
#include <Library/FrameBufferBltLib.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/PciEnumerationComplete.h>
#include <Protocol/PciIo.h>

#include "LoongsonLogo.h"


/* ---------------- hardware constants (PMON port) ---------------- */

#define LS2K_I2C0_BASE          0x1fe21000
#define LS2K_I2C1_BASE          0x1fe21800
#define SII9022A_ADDR           0x39        /* (0x72 / 2) */

#define LS2K_PIXCLK0_CTRL0      0x1fe004b0  /* pixel PLL 0 (DVO0) */
#define LS2K_PIXCLK1_CTRL0      0x1fe004c0  /* pixel PLL 1 (DVO1) */

#define DC_DVO0_OFF             0x1240
#define DC_DVO1_OFF             0x1250

/* buffer/pipe register offsets within one DVO block */
#define OF_BUF_CONFIG           0x000
#define OF_BUF_ADDR             0x020
#define OF_BUF_STRIDE           0x040
#define OF_DITHER_CONFIG        0x120
#define OF_PAN_CONFIG           0x180
#define OF_PAN_TIMING           0x1a0
#define OF_HDISPLAY             0x1c0
#define OF_HSYNC                0x1e0
#define OF_VDISPLAY             0x240
#define OF_VSYNC                0x260
#define OF_DBLBUF               0x340

/* opencores I2C registers/commands */
#define I2C_PRER_LO             0x0
#define I2C_PRER_HI             0x1
#define I2C_CTR                 0x2
#define I2C_TXR                 0x3
#define I2C_RXR                 0x3
#define I2C_CR                  0x4
#define I2C_SR                  0x4

#define CR_START                0x80
#define CR_STOP                 0x40
#define CR_READ                 0x20
#define CR_WRITE                0x10
#define CR_IACK                 0x01
#define CR_ACK                  0x08
#define SR_NOACK                0x80
#define SR_BUSY                 0x40
#define SR_TIP                  0x02

/* 1024x768@60 timing, verbatim from the PMON mode table */
#define MODE_HR                 1024
#define MODE_VR                 768
#define MODE_HSS                1080
#define MODE_HSE                1184
#define MODE_HFL                1344
#define MODE_VSS                769
#define MODE_VSE                772
#define MODE_VFL                795
#define MODE_PCLK_KHZ           64110

#define MODE_STRIDE             ((MODE_HR * 4 + 255) & ~255)   /* 4096 */

/* ---------------- state ---------------- */

STATIC UINT32           *mFrameBuffer;   /* identity mapping shared with GOP clients */
STATIC EFI_PHYSICAL_ADDRESS mFbPhys;     /* DC scanout address */
STATIC UINTN             mDcBase;         /* uncached DC MMIO base */
STATIC FRAME_BUFFER_CONFIGURE *mBltConfig;
STATIC BOOLEAN          mDvo0Ready;
STATIC BOOLEAN          mDvo1Ready;

STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL           mGop;
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE      mGopMode;
STATIC EFI_GRAPHICS_OUTPUT_MODE_INFORMATION    mGopInfo;

/* ---------------- opencores I2C (PMON i2c.c port) ---------------- */

STATIC inline VOID I2cWriteReg (UINTN Base, UINTN Off, UINT8 Val)
{
  MmioWrite8 (Base + Off, Val);
}

STATIC inline UINT8 I2cReadReg (UINTN Base, UINTN Off)
{
  return MmioRead8 (Base + Off);
}

STATIC BOOLEAN I2cWaitClear (UINTN Base, UINT8 Mask)
{
  for (UINTN Poll = 0; Poll < 10000; ++Poll) {
    if ((I2cReadReg (Base, I2C_SR) & Mask) == 0) {
      return TRUE;
    }
  }
  return FALSE;
}

STATIC BOOLEAN I2cStop (UINTN Base)
{
  I2cWriteReg (Base, I2C_CR, CR_STOP);
  return I2cWaitClear (Base, SR_BUSY | SR_TIP);
}

STATIC BOOLEAN I2cSend (UINTN Base, UINT8 Byte, UINT8 Command)
{
  I2cWriteReg (Base, I2C_TXR, Byte);
  I2cWriteReg (Base, I2C_CR, Command | CR_WRITE);
  return I2cWaitClear (Base, SR_TIP) && ((I2cReadReg (Base, I2C_SR) & SR_NOACK) == 0);
}

STATIC VOID LsI2cInit (UINTN Base)
{
  I2cWriteReg (Base, I2C_CTR, 0);
  I2cWriteReg (Base, I2C_PRER_LO, 0x64);
  I2cWriteReg (Base, I2C_PRER_HI, 0x04);
  I2cWriteReg (Base, I2C_CTR, 0x80);
}

STATIC BOOLEAN SiiWrite8 (UINTN Base, UINT8 Reg, UINT8 Val)
{
  BOOLEAN Sent = I2cSend (Base, SII9022A_ADDR << 1, CR_START) &&
                 I2cSend (Base, Reg, 0) && I2cSend (Base, Val, 0);
  return I2cStop (Base) && Sent;
}

STATIC BOOLEAN SiiRead8 (UINTN Base, UINT8 Reg, UINT8 *Val)
{
  BOOLEAN Ready = I2cSend (Base, SII9022A_ADDR << 1, CR_START) &&
                  I2cSend (Base, Reg, 0) && I2cSend (Base, (SII9022A_ADDR << 1) | 1, CR_START);
  if (Ready) {
    I2cWriteReg (Base, I2C_CR, CR_READ | CR_ACK);  // NACK the final byte
    Ready = I2cWaitClear (Base, SR_TIP);
    if (Ready) {
      *Val = I2cReadReg (Base, I2C_RXR);
    }
  }
  return I2cStop (Base) && Ready;
}

STATIC BOOLEAN Sii9022aInit (UINTN PhysicalBase)
{
  UINTN Base = LS_MMIO_UNCACHED (PhysicalBase);
  UINT8 Id0, Id1, Id2, Power, Control;
  LsI2cInit (Base);
  if (!SiiWrite8 (Base, 0xc7, 0) || !SiiRead8 (Base, 0x1b, &Id0) ||
      !SiiRead8 (Base, 0x1c, &Id1) || !SiiRead8 (Base, 0x1d, &Id2)) {
    return FALSE;
  }
  // TPI device ID identifies the encoder. The next bytes report revisions.
  if (Id0 != 0xb0) {
    DEBUG ((DEBUG_WARN, "%a: SII9022A ID %02x %02x %02x\n", __func__, Id0, Id1, Id2));
    return FALSE;
  }
  if (!SiiRead8 (Base, 0x1e, &Power) || !SiiWrite8 (Base, 0x1e, Power & ~3) ||
      !SiiRead8 (Base, 0x1a, &Control) || !SiiWrite8 (Base, 0x1a, Control & ~BIT4)) {
    return FALSE;
  }

  DEBUG ((DEBUG_INFO, "%a: SII9022 at %lx, ID %02x %02x %02x\n",
          __func__, PhysicalBase, Id0, Id1, Id2));
  return TRUE;
}

/* ---------------- pixel PLL + DC programming (PMON dc.c port) ---------------- */

STATIC VOID Write64 (UINTN Base, UINT64 Val)
{
  MmioWrite64 (Base, Val);
}

/**
  Program one pixel PLL. Register layout per PMON config_pll().
**/
STATIC BOOLEAN ConfigPixPll (UINTN Base, UINTN Loopc, UINTN Frefc, UINTN Pstdiv)
{
  UINT64  Out;

  Out = (1ULL << 7) | (1ULL << 42) | (3ULL << 10) |
        ((UINT64)Loopc << 32) | ((UINT64)Frefc << 26);

  Write64 (Base + 0, 0);
  Write64 (Base + 0, 1ULL << 19);
  Write64 (Base + 0, Out);
  Write64 (Base + 8, Pstdiv);
  Out |= (1ULL << 2);
  Write64 (Base + 0, Out);

  for (UINTN Poll = 0; Poll < 100000; ++Poll) {
    if ((MmioRead64 (Base) & BIT16) != 0) {
      Write64 (Base, Out | 1);
      return TRUE;
    }
  }
  return FALSE;
}

/**
  Search pixel PLL parameters (PMON cal_freq, kHz domain).
**/
STATIC BOOLEAN CalPixPll (UINT32 PixclockKHz, OUT UINTN *Loopc, OUT UINTN *Frefc, OUT UINTN *Pstdiv)
{
  UINTN       A, B, C;
  UINT64      Min;
  UINTN       Pst, Refc, Loop;
  BOOLEAN     Found = FALSE;

  Min = 1000;
  for (Pst = 1; Pst < 64; Pst++) {
    A = (UINTN)PixclockKHz * Pst;
    for (Refc = 3; Refc < 6; Refc++) {
      for (Loop = 24; Loop < 161; Loop++) {
        if ((Loop < 12 * Refc) || (Loop > 32 * Refc)) {
          continue;
        }
        B = 100000UL * Loop / Refc;
        C = (A > B) ? (A - B) : (B - A);
        if (C < Min) {
          Min   = C;
          *Pstdiv = Pst;
          *Loopc  = Loop;
          *Frefc  = Refc;
          Found   = TRUE;
        }
      }
    }
  }
  return Found;
}

STATIC VOID ConfigPipe (UINTN Pipe, EFI_PHYSICAL_ADDRESS FbPhys)
{
  UINTN  Base = mDcBase + Pipe;

  MmioWrite32 (Base + OF_BUF_CONFIG, 0x00000000);
  MmioWrite32 (Base + OF_BUF_ADDR, (UINT32)FbPhys);
  MmioWrite32 (Base + OF_DBLBUF, (UINT32)FbPhys);
  MmioWrite32 (Base + OF_DITHER_CONFIG, 0x00000000);
  MmioWrite32 (Base + OF_PAN_CONFIG, 0x80001311);
  MmioWrite32 (Base + OF_PAN_TIMING, 0x00000000);

  MmioWrite32 (Base + OF_HDISPLAY, (MODE_HFL << 16) | MODE_HR);
  MmioWrite32 (Base + OF_HSYNC, 0x40000000u | (MODE_HSE << 16) | MODE_HSS);
  MmioWrite32 (Base + OF_VDISPLAY, (MODE_VFL << 16) | MODE_VR);
  MmioWrite32 (Base + OF_VSYNC, 0x40000000u | (MODE_VSE << 16) | MODE_VSS);

  MmioWrite32 (Base + OF_BUF_STRIDE, MODE_STRIDE);
  /* Start 32bpp scanout after both buffer addresses, stride and timings are valid. */
  MmioWrite32 (Base + OF_BUF_CONFIG, 0x00100104);
}

/* ---------------- logo ---------------- */

/**
  Paint the boot logo centered on the framebuffer (2x nearest scaling of
  the 512x256 source so it fills 1024x512 of the 1024x768 panel).
**/
STATIC VOID PaintLogo (VOID)
{
  UINT32  Y;
  UINT32  X;
  UINT32  OffX = 0;
  UINT32  OffY = (MODE_VR - LOGO_HEIGHT * 2) / 2;

  //
  // Dark navy backdrop matching the logo artwork.
  //
  for (Y = 0; Y < MODE_VR; Y++) {
    UINT32  *Line = mFrameBuffer + (UINTN)Y * (MODE_STRIDE / 4);
    UINT8   T     = (UINT8)(Y * 255 / MODE_VR);
    UINT32  Pix   = 0xFF000000u |
                    ((UINT32)(10 + (34 - 10) * T / 255) << 16) |
                    ((UINT32)(14 + (26 - 14) * T / 255) << 8) |
                    (UINT32)(38 + (90 - 38) * T / 255);
    for (X = 0; X < MODE_HR; X++) {
      Line[X] = Pix;
    }
  }

  for (Y = 0; Y < LOGO_HEIGHT; Y++) {
    CONST UINT32  *Src = &mLoongsonLogo[Y * LOGO_WIDTH];
    UINT32        *Dst = mFrameBuffer + (UINTN)(OffY + Y * 2) * (MODE_STRIDE / 4) + OffX;
    for (X = 0; X < LOGO_WIDTH; X++) {
      UINT32  Pix = Src[X];
      UINT32  R   = (Pix >> 16) & 0xff;
      UINT32  G   = (Pix >> 8) & 0xff;
      UINT32  B   = Pix & 0xff;
      UINT32  Out = (R << 16) | (G << 8) | B;
      Dst[X * 2]        = Out;
      Dst[X * 2 + 1]    = Out;
      Dst[(MODE_STRIDE / 4) + X * 2]     = Out;
      Dst[(MODE_STRIDE / 4) + X * 2 + 1] = Out;
    }
  }

  MemoryFence ();
}

/* ---------------- GOP ---------------- */

STATIC EFI_STATUS EFIAPI
GopQueryMode (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL                   *This,
  IN  UINT32                                         ModeNumber,
  OUT UINTN                                          *SizeOfInfo,
  OUT EFI_GRAPHICS_OUTPUT_MODE_INFORMATION           **Info
  )
{
  if ((Info == NULL) || (SizeOfInfo == NULL) || (ModeNumber >= 1)) {
    return EFI_INVALID_PARAMETER;
  }

  *SizeOfInfo = sizeof (mGopInfo);
  *Info       = AllocateCopyPool (sizeof (mGopInfo), &mGopInfo);
  if (*Info == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
GopSetMode (IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *This, IN UINT32  ModeNumber)
{
  if (ModeNumber >= 1) {
    return EFI_UNSUPPORTED;
  }

  ZeroMem (mFrameBuffer, mGopMode.FrameBufferSize);
  MemoryFence ();
  if (mDvo0Ready) {
    ConfigPipe (DC_DVO0_OFF, mFbPhys);
  }
  if (mDvo1Ready) {
    ConfigPipe (DC_DVO1_OFF, mFbPhys);
  }

  mGopMode.Mode = 0;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
GopBlt (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL       *This,
  IN  EFI_GRAPHICS_OUTPUT_BLT_PIXEL      *BltBuffer OPTIONAL,
  IN  EFI_GRAPHICS_OUTPUT_BLT_OPERATION  BltOperation,
  IN  UINTN                              SourceX,
  IN  UINTN                              SourceY,
  IN  UINTN                              DestinationX,
  IN  UINTN                              DestinationY,
  IN  UINTN                              Width,
  IN  UINTN                              Height,
  IN  UINTN                              Delta OPTIONAL
  )
{
  EFI_STATUS Status;
  if ((Width == 0) || (Height == 0) || (Width > MODE_HR) || (Height > MODE_VR) ||
      ((BltOperation != EfiBltVideoToVideo) && (BltBuffer == NULL))) {
    return EFI_INVALID_PARAMETER;
  }
  if (((BltOperation == EfiBltVideoToVideo) || (BltOperation == EfiBltVideoToBltBuffer)) &&
      ((SourceX > MODE_HR - Width) || (SourceY > MODE_VR - Height))) {
    return EFI_INVALID_PARAMETER;
  }
  if ((BltOperation != EfiBltVideoToBltBuffer) &&
      ((DestinationX > MODE_HR - Width) || (DestinationY > MODE_VR - Height))) {
    return EFI_INVALID_PARAMETER;
  }
  Status = FrameBufferBlt (mBltConfig, BltBuffer, BltOperation, SourceX, SourceY,
                           DestinationX, DestinationY, Width, Height, Delta);
  if (!EFI_ERROR (Status) && (BltOperation != EfiBltVideoToBltBuffer)) {
    MemoryFence ();
  }
  return Status;
}

/* Install GOP on the enumerated DC handle so GraphicsConsoleDxe and BDS
   can resolve the same PCI device path. */
STATIC EFI_HANDLE FindDisplayController (VOID)
{
  EFI_HANDLE *Handles;
  EFI_HANDLE Found = NULL;
  EFI_PCI_IO_PROTOCOL *PciIo;
  UINTN Count, Index, Segment, Bus, Device, Function;
  EFI_STATUS Status;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiPciIoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return NULL;
  }
  for (Index = 0; Index < Count; ++Index) {
    Status = gBS->HandleProtocol (Handles[Index], &gEfiPciIoProtocolGuid, (VOID **)&PciIo);
    if (!EFI_ERROR (Status) &&
        !EFI_ERROR (PciIo->GetLocation (PciIo, &Segment, &Bus, &Device, &Function)) &&
        (Segment == 0) && (Bus == 0) && (Device == 6) && (Function == 0)) {
      Found = Handles[Index];
      break;
    }
  }
  FreePool (Handles);
  return Found;
}

EFI_STATUS
EFIAPI
LoongsonDisplayDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  UINT32      Bar0;
  UINTN       ConfigSize = 0;
  UINTN       Loopc, Frefc, Pstdiv;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR Descriptor;
  BOOLEAN     Uncached = FALSE;
  BOOLEAN     EducationEncoder;
  UINTN       FrameBytes = (UINTN)MODE_STRIDE * MODE_VR;
  EFI_HANDLE  Handle = FindDisplayController ();

  if (Handle == NULL) {
    return EFI_NOT_FOUND;
  }

  //
  // DC is PCI device 0:6:0; take its MMIO BAR0 (PMON reads the same BAR).
  //
  // A device only answers memory cycles while COMMAND.MEM is set, and PCI
  // enumeration on this platform leaves it clear (so the MMIO window at
  // 0x60000000 decodes to nobody).  Enable it before touching the BAR.
  //
  PciOr16 (PCI_LIB_ADDRESS (0, 6, 0, PCI_COMMAND_OFFSET),
           EFI_PCI_COMMAND_MEMORY_SPACE | EFI_PCI_COMMAND_BUS_MASTER);

  LoongsonBootLogEvent (BOOTLOG_DXE_ENTRY, 0);

  Bar0 = PciRead32 (PCI_LIB_ADDRESS (0, 6, 0, 0x10));
  /* The log slot carries 24 bits: drop the low 12 zero bits of the BAR. */
  LoongsonBootLogEvent (BOOTLOG_DXE_DISPLAY, Bar0 >> 12);
  if ((Bar0 & 0xfffffff0u) == 0 || (Bar0 & 0xfffffff0u) == 0xfffffff0u) {
    DEBUG ((DEBUG_WARN, "%a: DC BAR0 is not assigned (%08x)\n", __func__, Bar0));
    return EFI_NOT_READY;
  }
  mDcBase = LS_MMIO_UNCACHED (Bar0 & 0xfffffff0u);

  // Education Pi uses DVO0/I2C0. The PAI_UDB reference firmware uses I2C1.
  EducationEncoder = Sii9022aInit (LS2K_I2C0_BASE);
  if (EducationEncoder || Sii9022aInit (LS2K_I2C1_BASE)) {
    LoongsonBootLogEvent (BOOTLOG_DXE_SII_FOUND, 0);
  } else {
    DEBUG ((DEBUG_WARN, "%a: SII9022A unavailable on I2C0/I2C1, DC scanout only\n", __func__));
    LoongsonBootLogEvent (BOOTLOG_DXE_SII_MISSING, 0);
  }

  if (!CalPixPll (MODE_PCLK_KHZ, &Loopc, &Frefc, &Pstdiv)) {
    DEBUG ((DEBUG_ERROR, "%a: pixel PLL search failed\n", __func__));
    return EFI_UNSUPPORTED;
  }

  // Stop scanout before reprogramming PLLs. DVO1 is unconnected on the
  // Education Pi. On other wiring, drive each usable output independently.
  MmioWrite32 (mDcBase + DC_DVO0_OFF + OF_BUF_CONFIG, 0);
  MmioWrite32 (mDcBase + DC_DVO1_OFF + OF_BUF_CONFIG, 0);
  mDvo0Ready = ConfigPixPll (LS_MMIO_UNCACHED (LS2K_PIXCLK0_CTRL0), Loopc, Frefc, Pstdiv);
  mDvo1Ready = !EducationEncoder &&
               ConfigPixPll (LS_MMIO_UNCACHED (LS2K_PIXCLK1_CTRL0), Loopc, Frefc, Pstdiv);
  if (!mDvo0Ready && !mDvo1Ready) {
    DEBUG ((DEBUG_ERROR, "%a: no active pixel PLL\n", __func__));
    return EFI_TIMEOUT;
  }
  DEBUG ((DEBUG_INFO, "%a: pixel outputs DVO0=%u DVO1=%u\n", __func__, mDvo0Ready, mDvo1Ready));

  //
  // 1024x768x4 = 3 MiB scanout buffer.  Keep it in the low DRAM window
  // (0x00200000-0x0F000000) like PMON, which parks its framebuffer at
  // 0x05000000; the DC DMA path to the high window (0x90000000+) is not
  // proven on this chip.
  //
  mFbPhys = 0x0EFFFFFF;
  Status  = gBS->AllocatePages (
                   AllocateMaxAddress,
                   EfiReservedMemoryType,  // OS may continue using the GOP framebuffer
                   EFI_SIZE_TO_PAGES ((UINTN)MODE_STRIDE * MODE_VR),
                   &mFbPhys
                   );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  // GENCFG2[3] selects coherent DMA for the display controller (manual 5.3).
  // If that setting cannot be read back, map the reserved scanout pages
  // uncached, including the identity mapping exposed to GOP consumers.
  UINTN GeneralConfig2 = LS_MMIO_UNCACHED (0x1fe00430);
  MmioOr32 (GeneralConfig2, BIT3);
  if ((MmioRead32 (GeneralConfig2) & BIT3) == 0) {
    Status = gDS->GetMemorySpaceDescriptor (mFbPhys, &Descriptor);
    if (!EFI_ERROR (Status)) {
      UINT64 OtherAttributes = Descriptor.Attributes &
        ~(EFI_MEMORY_UC | EFI_MEMORY_WC | EFI_MEMORY_WT | EFI_MEMORY_WB | EFI_MEMORY_UCE);
      Status = gDS->SetMemorySpaceAttributes (mFbPhys, FrameBytes, OtherAttributes | EFI_MEMORY_UC);
    }
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "%a: cannot map scanout pages uncached: %r\n", __func__, Status));
      gBS->FreePages (mFbPhys, EFI_SIZE_TO_PAGES (FrameBytes));
      return Status;
    }
    Uncached = TRUE;
  }
  DEBUG ((DEBUG_INFO, "%a: scanout %a\n", __func__, Uncached ? "uncached" : "coherent"));
  mFrameBuffer = (UINT32 *)(UINTN)mFbPhys;
  ZeroMem (mFrameBuffer, (UINTN)MODE_STRIDE * MODE_VR);

  mGopInfo.Version                    = 0;
  mGopInfo.HorizontalResolution       = MODE_HR;
  mGopInfo.VerticalResolution         = MODE_VR;
  mGopInfo.PixelFormat                = PixelBlueGreenRedReserved8BitPerColor;
  mGopInfo.PixelsPerScanLine          = MODE_STRIDE / 4;
  mGopInfo.PixelInformation.RedMask   = 0x00ff0000;
  mGopInfo.PixelInformation.GreenMask = 0x0000ff00;
  mGopInfo.PixelInformation.BlueMask  = 0x000000ff;
  mGopInfo.PixelInformation.ReservedMask = 0xff000000;

  mGopMode.MaxMode         = 1;
  mGopMode.Mode            = 0;
  mGopMode.Info            = &mGopInfo;
  mGopMode.SizeOfInfo      = sizeof (mGopInfo);
  mGopMode.FrameBufferBase = mFbPhys;
  mGopMode.FrameBufferSize = (UINTN)MODE_STRIDE * MODE_VR;

  mGop.QueryMode = GopQueryMode;
  mGop.SetMode   = GopSetMode;
  mGop.Blt       = GopBlt;
  mGop.Mode      = &mGopMode;

  Status = FrameBufferBltConfigure (mFrameBuffer, &mGopInfo, NULL, &ConfigSize);
  if (Status == RETURN_BUFFER_TOO_SMALL) {
    mBltConfig = AllocatePool (ConfigSize);
    Status = (mBltConfig == NULL) ? EFI_OUT_OF_RESOURCES :
             FrameBufferBltConfigure (mFrameBuffer, &mGopInfo, mBltConfig, &ConfigSize);
  }
  if (!EFI_ERROR (Status)) {
    GopSetMode (&mGop, 0);
    PaintLogo ();
    Status = gBS->InstallMultipleProtocolInterfaces (
                    &Handle, &gEfiGraphicsOutputProtocolGuid, &mGop, NULL);
    if (EFI_ERROR (Status)) {
      MmioWrite32 (mDcBase + DC_DVO0_OFF + OF_BUF_CONFIG, 0);
      MmioWrite32 (mDcBase + DC_DVO1_OFF + OF_BUF_CONFIG, 0);
    }
  }
  if (EFI_ERROR (Status)) {
    LoongsonBootLogEvent (BOOTLOG_DXE_GOP_FAIL, (UINT32)Status);
    if (mBltConfig != NULL) {
      FreePool (mBltConfig);
    }
    if (!Uncached || !EFI_ERROR (gDS->SetMemorySpaceAttributes (mFbPhys, FrameBytes, Descriptor.Attributes))) {
      gBS->FreePages (mFbPhys, EFI_SIZE_TO_PAGES (FrameBytes));
    }
    return Status;
  }
  LoongsonBootLogEvent (BOOTLOG_DXE_GOP_READY, ((UINT32)MODE_HR << 12) | (UINT32)MODE_VR);
  DEBUG ((DEBUG_INFO, "%a: DC@%lx fb=%lx GOP ready (1024x768-32)\n", __func__, mDcBase, mFbPhys));
  return EFI_SUCCESS;
}
