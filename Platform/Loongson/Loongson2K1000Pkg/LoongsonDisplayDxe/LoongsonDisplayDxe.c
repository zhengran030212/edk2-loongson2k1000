/** @file
  Loongson 2K1000LA display (DC + SII9022A HDMI) GOP driver.

  Brings up the on-chip display controller and the SiI9022A HDMI
  transmitter using the detected I2C bus and monitor timings, allocates a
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

#include "DisplayModes.h"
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
#define DC_CRTC_ANCHORED        BIT24
#define DC_XRGB8888             (BIT20 | 4u)
#define DC_XRGB8888_ENABLE      (DC_XRGB8888 | BIT8)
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

#define DDC_ADDRESS             0x50
#define SII_SYSTEM_CONTROL      0x1a
#define SII_DDC_REQUEST         BIT2
#define SII_DDC_GRANT           BIT1
#define SII_DDC_BITS            (SII_DDC_REQUEST | SII_DDC_GRANT)
#define SR_ARB_LOST             BIT5

/* ---------------- state ---------------- */

STATIC UINT32           *mFrameBuffer;   /* identity mapping shared with GOP clients */
STATIC EFI_PHYSICAL_ADDRESS mFbPhys;     /* DC scanout address */
STATIC UINTN             mDcBase;         /* uncached DC MMIO base */
STATIC FRAME_BUFFER_CONFIGURE *mBltConfig;
STATIC UINTN             mEncoderBase;    // uncached I2C base, or zero for DC only
STATIC BOOLEAN           mEncoderUnresponsive;
STATIC DISPLAY_MODES     mModes;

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
    gBS->Stall (2);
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
  return I2cWaitClear (Base, SR_TIP) && ((I2cReadReg (Base, I2C_SR) & (SR_NOACK | SR_ARB_LOST)) == 0);
}

STATIC VOID LsI2cInit (UINTN Base)
{
  I2cWriteReg (Base, I2C_CTR, 0);
  I2cWriteReg (Base, I2C_PRER_LO, 0x64);
  I2cWriteReg (Base, I2C_PRER_HI, 0x04);
  I2cWriteReg (Base, I2C_CTR, 0x80);
}

STATIC BOOLEAN SiiWrite (UINTN Base, UINT8 Reg, CONST UINT8 *Bytes, UINTN Count)
{
  BOOLEAN Ok = I2cSend (Base, SII9022A_ADDR << 1, CR_START) && I2cSend (Base, Reg, 0);
  for (UINTN I = 0; Ok && I < Count; ++I) {
    Ok = I2cSend (Base, Bytes[I], 0);
  }
  return I2cStop (Base) && Ok;
}

STATIC BOOLEAN SiiWrite8 (UINTN Base, UINT8 Reg, UINT8 Val)
{
  return SiiWrite (Base, Reg, &Val, 1);
}

STATIC BOOLEAN I2cReadBytes (UINTN Base, UINT8 Address, UINT8 Offset, UINT8 *Bytes, UINTN Count)
{
  BOOLEAN Ok = I2cSend (Base, Address << 1, CR_START) && I2cSend (Base, Offset, 0) &&
               I2cSend (Base, (Address << 1) | 1, CR_START);
  for (UINTN I = 0; Ok && I < Count; ++I) {
    I2cWriteReg (Base, I2C_CR, CR_READ | ((I + 1 == Count) ? CR_ACK : 0));
    Ok = I2cWaitClear (Base, SR_TIP) && ((I2cReadReg (Base, I2C_SR) & SR_ARB_LOST) == 0);
    if (Ok) {
      Bytes[I] = I2cReadReg (Base, I2C_RXR);
    }
  }
  return I2cStop (Base) && Ok;
}

STATIC BOOLEAN SiiRead8 (UINTN Base, UINT8 Reg, UINT8 *Val)
{
  return I2cReadBytes (Base, SII9022A_ADDR, Reg, Val, 1);
}

STATIC BOOLEAN WaitDdc (UINTN Base, UINT8 Mask, UINT8 Expected, UINT8 *Control)
{
  for (UINTN Poll = 0; Poll < 100; ++Poll) {
    if (!SiiRead8 (Base, SII_SYSTEM_CONTROL, Control)) {
      return FALSE;
    }
    if ((*Control & Mask) == Expected) {
      return TRUE;
    }
    gBS->Stall (2000);
  }
  return FALSE;
}

STATIC BOOLEAN ReleaseDdc (UINTN Base)
{
  UINT8 Control;
  // The SiI902x needs a bus-free interval after downstream STOP.
  gBS->Stall (30);
  for (UINTN Try = 0; Try < 5; ++Try) {
    if (SiiRead8 (Base, SII_SYSTEM_CONTROL, &Control) &&
        SiiWrite8 (Base, SII_SYSTEM_CONTROL, Control & ~SII_DDC_BITS) &&
        WaitDdc (Base, SII_DDC_BITS, 0, &Control)) {
      return TRUE;
    }
    gBS->Stall (1000);
  }
  return FALSE;
}

STATIC VOID ReadMonitor (UINTN Base)
{
  UINT8 BaseBlock[EDID_BLOCK_SIZE], Extension[EDID_BLOCK_SIZE], Control;
  BOOLEAN Valid = FALSE;
  BOOLEAN HaveExtension = FALSE;

  if (!SiiRead8 (Base, SII_SYSTEM_CONTROL, &Control)) {
    return;
  }
  if (SiiWrite8 (Base, SII_SYSTEM_CONTROL, Control | SII_DDC_REQUEST) &&
      WaitDdc (Base, SII_DDC_BITS, SII_DDC_BITS, &Control) &&
      SiiWrite8 (Base, SII_SYSTEM_CONTROL, Control)) {
    gBS->Stall (30);
    Valid = I2cReadBytes (Base, DDC_ADDRESS, 0, BaseBlock, sizeof (BaseBlock)) &&
            ValidEdidBase (BaseBlock);
    if (Valid && (BaseBlock[126] != 0)) {
      gBS->Stall (30);
      HaveExtension = I2cReadBytes (Base, DDC_ADDRESS, EDID_BLOCK_SIZE, Extension, sizeof (Extension));
    }
  }
  if (ReleaseDdc (Base) && Valid) {
    GetMonitorModes (&mModes, BaseBlock, HaveExtension ? Extension : NULL);
  }
}

// Direct DDC may coexist with the transmitter TPI on the same bus.
// The selected I2C controller has already been initialized by the probe.
// Accept the data only after checking the digital EDID and checksum.
STATIC VOID ReadDirectDdc (UINTN PhysicalBase)
{
  UINTN  Base = LS_MMIO_UNCACHED (PhysicalBase);
  UINT8  Block[EDID_BLOCK_SIZE], Extension[EDID_BLOCK_SIZE];
  BOOLEAN HaveExtension = FALSE;

  if (!I2cReadBytes (Base, DDC_ADDRESS, 0, Block, sizeof (Block)) ||
      !ValidEdidBase (Block)) {
    return;
  }

  if (Block[126] != 0) {
    gBS->Stall (30);
    HaveExtension = I2cReadBytes (Base, DDC_ADDRESS, EDID_BLOCK_SIZE, Extension, sizeof (Extension));
  }
  GetMonitorModes (&mModes, Block, HaveExtension ? Extension : NULL);
}

STATIC BOOLEAN Sii9022aInit (UINTN PhysicalBase)
{
  UINTN Base = LS_MMIO_UNCACHED (PhysicalBase);
  UINT8 Id0, Id1, Id2, Power;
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
  if (!SiiRead8 (Base, 0x1e, &Power) || !SiiWrite8 (Base, 0x1e, Power & ~3)) {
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

STATIC UINT32 Stride (CONST DISPLAY_TIMING *T)
{
  return ALIGN_VALUE ((UINT32)T->Width * sizeof (UINT32), 256);
}

STATIC UINTN FrameSize (CONST DISPLAY_TIMING *T)
{
  return (UINTN)Stride (T) * T->Height;
}

STATIC VOID ConfigPipe (UINTN Pipe, EFI_PHYSICAL_ADDRESS FbPhys, CONST DISPLAY_TIMING *T)
{
  UINTN  Base = mDcBase + Pipe;

  MmioWrite32 (Base + OF_BUF_CONFIG, 0x00000000);
  MmioWrite32 (Base + OF_BUF_ADDR, (UINT32)FbPhys);
  MmioWrite32 (Base + OF_DBLBUF, (UINT32)FbPhys);
  MmioWrite32 (Base + OF_DITHER_CONFIG, 0x00000000);
  MmioWrite32 (Base + OF_PAN_CONFIG, 0x80001311);
  MmioWrite32 (Base + OF_PAN_TIMING, 0x00000000);

  MmioWrite32 (Base + OF_HDISPLAY, ((UINT32)T->HTotal << 16) | T->Width);
  MmioWrite32 (Base + OF_HSYNC, BIT30 | (T->HNegative ? BIT31 : 0) | ((UINT32)T->HEnd << 16) | T->HStart);
  MmioWrite32 (Base + OF_VDISPLAY, ((UINT32)T->VTotal << 16) | T->Height);
  MmioWrite32 (Base + OF_VSYNC, BIT30 | (T->VNegative ? BIT31 : 0) | ((UINT32)T->VEnd << 16) | T->VStart);

  MmioWrite32 (Base + OF_BUF_STRIDE, Stride (T));
  /* Start 32bpp scanout after both buffer addresses, stride and timings are valid. */
  MmioWrite32 (Base + OF_BUF_CONFIG, DC_XRGB8888_ENABLE);
}

STATIC BOOLEAN SiiSetVideo (CONST DISPLAY_MODE *Mode)
{
  CONST DISPLAY_TIMING *T = &Mode->Timing;
  UINT32 Pixels = (UINT32)T->HTotal * T->VTotal;
  UINT16 Clock = (UINT16)((Mode->ClockKHz + 5) / 10);
  UINT8 Control;
  // SiI9022A TPI 0x00..0x07: clock in 10 kHz, Hz, total pixels and total lines.
  UINT8 Video[] = {
    (UINT8)Clock, (UINT8)(Clock >> 8), (UINT8)((Mode->ClockKHz * 1000 + Pixels / 2) / Pixels), 0,
    (UINT8)T->HTotal, (UINT8)(T->HTotal >> 8), (UINT8)T->VTotal, (UINT8)(T->VTotal >> 8)
  };
  // Firmware sends RGB video in DVI-compatible mode, no audio or InfoFrames.
  // Program the 1x, 24-bit falling-edge input after leaving TMDS power-down.
  return SiiRead8 (mEncoderBase, SII_SYSTEM_CONTROL, &Control) &&
         SiiWrite8 (mEncoderBase, SII_SYSTEM_CONTROL, Control & ~(BIT4 | BIT3 | BIT0)) &&
         SiiWrite (mEncoderBase, 0, Video, sizeof (Video)) &&
         SiiWrite8 (mEncoderBase, 8, 0x60) && SiiWrite8 (mEncoderBase, 9, 0) &&
         SiiWrite8 (mEncoderBase, 10, 0) && SiiWrite8 (mEncoderBase, 0x19, 0);
}

STATIC VOID StopScanout (VOID)
{
  MmioWrite32 (mDcBase + DC_DVO0_OFF + OF_BUF_CONFIG, 0);
  MmioWrite32 (mDcBase + DC_DVO1_OFF + OF_BUF_CONFIG, 0);
}

STATIC EFI_STATUS ApplyMode (CONST DISPLAY_MODE *Mode)
{
  BOOLEAN Dvo0, Dvo1;

  StopScanout ();
  Dvo0 = ConfigPixPll (LS_MMIO_UNCACHED (LS2K_PIXCLK0_CTRL0), Mode->Loop, Mode->Ref, Mode->Post);
  // The tested Education Pi LA routes pixels through DVO0 even when
  // TPI is on I2C1. Do not start an unused second reader on that board.
  // Keep the dual-output fallback for unknown, encoder-less designs.
  Dvo1 = (mEncoderBase == 0) &&
         ConfigPixPll (LS_MMIO_UNCACHED (LS2K_PIXCLK1_CTRL0), Mode->Loop, Mode->Ref, Mode->Post);
  if (!Dvo0 && !Dvo1) {
    return EFI_TIMEOUT;
  }
  if (Dvo0) {
    ConfigPipe (DC_DVO0_OFF, mFbPhys, &Mode->Timing);
  }
  if (Dvo1) {
    ConfigPipe (DC_DVO1_OFF, mFbPhys, &Mode->Timing);
  }
  DEBUG ((DEBUG_INFO, "%a: pixel outputs DVO0=%u DVO1=%u\n", __func__, Dvo0, Dvo1));
  if ((mEncoderBase != 0) && !mEncoderUnresponsive && !SiiSetVideo (Mode)) {
    return EFI_DEVICE_ERROR;
  }

  if (Dvo0 && (mEncoderBase != 0)) {
    UINTN Config = mDcBase + DC_DVO0_OFF + OF_BUF_CONFIG;
    // Scan position advances even if the fetch engine has stalled.
    // Check after a frame and retry only the affected CRTC once.
    gBS->Stall (20000);
    if ((MmioRead32 (Config) & DC_CRTC_ANCHORED) != 0) {
      DEBUG ((DEBUG_WARN, "%a: restarting stalled DVO0 scanout\n", __func__));
      MmioWrite32 (Config, 0);
      gBS->Stall (2);
      MmioWrite32 (Config, DC_XRGB8888);
      MmioWrite32 (Config, DC_XRGB8888_ENABLE);
      gBS->Stall (20000);
      if ((MmioRead32 (Config) & DC_CRTC_ANCHORED) != 0) {
        return EFI_TIMEOUT;
      }
    }
  }
  return EFI_SUCCESS;
}

/* ---------------- logo ---------------- */

STATIC VOID PaintLogo (CONST DISPLAY_TIMING *T)
{
  UINT32 Scale = MIN (2u, MIN (T->Width / LOGO_WIDTH, T->Height / LOGO_HEIGHT));
  UINT32 Pitch = Stride (T) / sizeof (UINT32);
  UINT32 OffX = (T->Width - LOGO_WIDTH * Scale) / 2;
  UINT32 OffY = (T->Height - LOGO_HEIGHT * Scale) / 2;
  UINT32 X, Y;

  //
  // Dark navy backdrop matching the logo artwork.
  //
  for (Y = 0; Y < T->Height; Y++) {
    UINT32  *Line = mFrameBuffer + (UINTN)Y * Pitch;
    UINT8   Shade = (UINT8)(Y * 255 / T->Height);
    UINT32  Pix   = 0xFF000000u |
                    ((UINT32)(10 + (34 - 10) * Shade / 255) << 16) |
                    ((UINT32)(14 + (26 - 14) * Shade / 255) << 8) |
                    (UINT32)(38 + (90 - 38) * Shade / 255);
    for (X = 0; X < T->Width; X++) {
      Line[X] = Pix;
    }
  }

  for (Y = 0; Y < LOGO_HEIGHT * Scale; ++Y) {
    CONST UINT32 *Src = &mLoongsonLogo[(Y / Scale) * LOGO_WIDTH];
    UINT32 *Dst = mFrameBuffer + (UINTN)(OffY + Y) * Pitch + OffX;
    for (X = 0; X < LOGO_WIDTH * Scale; ++X) {
      Dst[X] = Src[X / Scale] & 0x00ffffff;
    }
  }
  MemoryFence ();
}

/* ---------------- GOP ---------------- */

STATIC VOID ModeInfo (CONST DISPLAY_TIMING *T, EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info)
{
  ZeroMem (Info, sizeof (*Info));
  Info->HorizontalResolution = T->Width;
  Info->VerticalResolution = T->Height;
  Info->PixelFormat = PixelBlueGreenRedReserved8BitPerColor;
  Info->PixelsPerScanLine = Stride (T) / sizeof (UINT32);
}

STATIC EFI_STATUS EFIAPI
GopQueryMode (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL           *This,
  IN  UINT32                                 ModeNumber,
  OUT UINTN                                  *SizeOfInfo,
  OUT EFI_GRAPHICS_OUTPUT_MODE_INFORMATION   **Info
  )
{
  if ((This == NULL) || (Info == NULL) || (SizeOfInfo == NULL) || (ModeNumber >= mModes.Count)) {
    return EFI_INVALID_PARAMETER;
  }
  *Info = AllocatePool (sizeof (**Info));
  if (*Info == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  ModeInfo (&mModes.Items[ModeNumber].Timing, *Info);
  *SizeOfInfo = sizeof (**Info);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
GopSetMode (IN EFI_GRAPHICS_OUTPUT_PROTOCOL *This, IN UINT32 ModeNumber)
{
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION Info;
  FRAME_BUFFER_CONFIGURE *NewConfig;
  UINTN ConfigSize = 0;
  EFI_STATUS Status;

  if (ModeNumber >= mModes.Count) {
    return EFI_UNSUPPORTED;
  }
  if (ModeNumber != mGopMode.Mode) {
    CONST DISPLAY_MODE *Mode = &mModes.Items[ModeNumber];
    ModeInfo (&Mode->Timing, &Info);
    Status = FrameBufferBltConfigure (mFrameBuffer, &Info, NULL, &ConfigSize);
    if (Status != RETURN_BUFFER_TOO_SMALL) {
      return Status;
    }
    NewConfig = AllocatePool (ConfigSize);
    if (NewConfig == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
    Status = FrameBufferBltConfigure (mFrameBuffer, &Info, NewConfig, &ConfigSize);
    if (EFI_ERROR (Status)) {
      FreePool (NewConfig);
      return Status;
    }
    Status = ApplyMode (Mode);
    if (EFI_ERROR (Status)) {
      FreePool (NewConfig);
      if ((mGopMode.Mode >= mModes.Count) || EFI_ERROR (ApplyMode (&mModes.Items[mGopMode.Mode]))) {
        StopScanout ();
        mGopMode.Mode = MAX_UINT32;
        mGopMode.FrameBufferSize = 0;
      }
      return Status;
    }
    if (mBltConfig != NULL) {
      FreePool (mBltConfig);
    }
    mBltConfig = NewConfig;
    mGopInfo = Info;
    mGopMode.Mode = ModeNumber;
    mGopMode.FrameBufferSize = FrameSize (&Mode->Timing);
  }
  ZeroMem (mFrameBuffer, mGopMode.FrameBufferSize);
  MemoryFence ();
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
  if (mGopMode.Mode >= mModes.Count) {
    return EFI_NOT_STARTED;
  }
  if (BltOperation >= EfiGraphicsOutputBltOperationMax) {
    return EFI_INVALID_PARAMETER;
  }
  if ((Width == 0) || (Height == 0) || (Width > mGopInfo.HorizontalResolution) || (Height > mGopInfo.VerticalResolution) ||
      ((BltOperation != EfiBltVideoToVideo) && (BltBuffer == NULL))) {
    return EFI_INVALID_PARAMETER;
  }
  if (((BltOperation == EfiBltVideoToVideo) || (BltOperation == EfiBltVideoToBltBuffer)) &&
      ((SourceX > mGopInfo.HorizontalResolution - Width) || (SourceY > mGopInfo.VerticalResolution - Height))) {
    return EFI_INVALID_PARAMETER;
  }
  if ((BltOperation != EfiBltVideoToBltBuffer) &&
      ((DestinationX > mGopInfo.HorizontalResolution - Width) || (DestinationY > mGopInfo.VerticalResolution - Height))) {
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
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR Descriptor;
  BOOLEAN     Uncached = FALSE;
  UINTN       FrameBytes;
  DISPLAY_MODES Recovery = { 0 };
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

  // Probe both buses. The tested Education Pi LA responds on I2C1 after SEC reset.
  if (Sii9022aInit (LS2K_I2C0_BASE)) {
    mEncoderBase = LS_MMIO_UNCACHED (LS2K_I2C0_BASE);
  } else if (Sii9022aInit (LS2K_I2C1_BASE)) {
    mEncoderBase = LS_MMIO_UNCACHED (LS2K_I2C1_BASE);
  }
  if (mEncoderBase != 0) {
    LoongsonBootLogEvent (BOOTLOG_DXE_SII_FOUND, 0);
    if (mEncoderBase == LS_MMIO_UNCACHED (LS2K_I2C1_BASE)) {
      // Education Pi LA wires the monitor directly to I2C1 alongside
      // the SiI9022A. Requesting the bridge's DDC mux holds SCL low
      // on this board and prevents subsequent TPI writes. A missing
      // EDID should use the recovery mode with the TPI still usable.
      gBS->Stall (1000);
      ReadDirectDdc (LS2K_I2C1_BASE);
    } else {
      ReadMonitor (mEncoderBase);
    }
  } else {
    DEBUG ((DEBUG_WARN, "%a: SII9022A unavailable on I2C0/I2C1, DC scanout only\n", __func__));
    LoongsonBootLogEvent (BOOTLOG_DXE_SII_MISSING, 0);
    ReadDirectDdc (LS2K_I2C1_BASE);
    if (mModes.Count == 0) {
      ReadDirectDdc (LS2K_I2C0_BASE);
    }
  }
  GetRecoveryMode (&Recovery);
  DEBUG ((DEBUG_INFO, "%a: EDID provides %u usable GOP mode(s)\n", __func__, mModes.Count));
  if (mModes.Count == 0) {
    mModes = Recovery;
  }
  // Reserve one low-memory scanout surface large enough for every published
  // mode and for recovery. Map entire pages even when the pitch has padding.
  UINTN RecoveryBytes = EFI_PAGES_TO_SIZE (EFI_SIZE_TO_PAGES (FrameSize (&Recovery.Items[0].Timing)));
  FrameBytes = RecoveryBytes;
  for (UINT32 N = 0; N < mModes.Count; ++N) {
    FrameBytes = MAX (FrameBytes, EFI_PAGES_TO_SIZE (EFI_SIZE_TO_PAGES (FrameSize (&mModes.Items[N].Timing))));
  }
  mFbPhys = 0x0EFFFFFF;
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiReservedMemoryType, EFI_SIZE_TO_PAGES (FrameBytes), &mFbPhys);
  if (EFI_ERROR (Status) && (FrameBytes > RecoveryBytes)) {
    mModes = Recovery;
    FrameBytes = RecoveryBytes;
    mFbPhys = 0x0EFFFFFF;
    Status = gBS->AllocatePages (AllocateMaxAddress, EfiReservedMemoryType, EFI_SIZE_TO_PAGES (FrameBytes), &mFbPhys);
  }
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
  ZeroMem (mFrameBuffer, FrameBytes);

  mGopMode.Mode            = MAX_UINT32;
  mGopMode.Info            = &mGopInfo;
  mGopMode.SizeOfInfo      = sizeof (mGopInfo);
  mGopMode.FrameBufferBase = mFbPhys;
  mGop.QueryMode = GopQueryMode;
  mGop.SetMode   = GopSetMode;
  mGop.Blt       = GopBlt;
  mGop.Mode      = &mGopMode;

  for (UINT32 N = 0; N < mModes.Count; ++N) {
    Status = GopSetMode (&mGop, N);
    if (!EFI_ERROR (Status)) {
      break;
    }
    DEBUG ((DEBUG_WARN, "%a: mode %u activation failed: %r\n", __func__, N, Status));
  }
  if (EFI_ERROR (Status)) {
    mModes = Recovery;
    Status = GopSetMode (&mGop, 0);
  }
  if (Status == EFI_DEVICE_ERROR) {
    // The control bus disappeared after identification. Keep a recovery
    // framebuffer and serial console even if the transmitter cannot be configured.
    DEBUG ((DEBUG_WARN, "%a: encoder programming failed, recovery DC scanout only\n", __func__));
    mEncoderUnresponsive = TRUE;
    Status = GopSetMode (&mGop, 0);
  }
  if (!EFI_ERROR (Status)) {
    mGopMode.MaxMode = mModes.Count;
    PaintLogo (&mModes.Items[mGopMode.Mode].Timing);
    // GraphicsConsole and UiApp must use the same boot timing as the DC,
    // including when the preferred mode is smaller than another advertised mode.
    PcdSet32S (PcdVideoHorizontalResolution, mGopInfo.HorizontalResolution);
    PcdSet32S (PcdVideoVerticalResolution, mGopInfo.VerticalResolution);
    PcdSet32S (PcdSetupVideoHorizontalResolution, mGopInfo.HorizontalResolution);
    PcdSet32S (PcdSetupVideoVerticalResolution, mGopInfo.VerticalResolution);
    Status = gBS->InstallMultipleProtocolInterfaces (
                    &Handle, &gEfiGraphicsOutputProtocolGuid, &mGop, NULL);
  }
  if (EFI_ERROR (Status)) {
    StopScanout ();
    LoongsonBootLogEvent (BOOTLOG_DXE_GOP_FAIL, (UINT32)Status);
    if (mBltConfig != NULL) {
      FreePool (mBltConfig);
    }
    if (!Uncached || !EFI_ERROR (gDS->SetMemorySpaceAttributes (mFbPhys, FrameBytes, Descriptor.Attributes))) {
      gBS->FreePages (mFbPhys, EFI_SIZE_TO_PAGES (FrameBytes));
    }
    return Status;
  }
  LoongsonBootLogEvent (BOOTLOG_DXE_GOP_READY, (mGopInfo.HorizontalResolution << 12) | mGopInfo.VerticalResolution);
  DEBUG ((DEBUG_INFO, "%a: DC@%lx fb=%lx GOP ready (%ux%u-32), pitch %u, modes %u\n", __func__,
          mDcBase, mFbPhys, mGopInfo.HorizontalResolution, mGopInfo.VerticalResolution,
          mGopInfo.PixelsPerScanLine * 4, mModes.Count));
  return EFI_SUCCESS;
}
