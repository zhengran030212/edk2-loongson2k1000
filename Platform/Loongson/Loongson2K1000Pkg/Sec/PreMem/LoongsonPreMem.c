/** @file
  Post-DDR SEC initialization for Loongson 2K1000LA, adapted from PMON.
  The reset assembly verifies the SEC stack before entering this XIP module.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <PiPei.h>
#include <Library/LoongsonBootLog.h>
#include <Library/Loongson2K1000.h>

#define UNCACHED(x) ((UINTN)LS_MMIO_UNCACHED (x))

#define UART0        UNCACHED (0x1fe20000)   /* console: RS232, pins 59/60 */
#define UART0_MIRROR UNCACHED (0x1fe20300)   /* mirror:  LVTTL, pins 8/10 */

#define UART_LSR_THR_EMPTY  0x20
#define UART_MIRROR_GUARD   0x800       /* bounded polls for a mirror port */
#define SYSCONF(x)  UNCACHED (0x1fe00000 + (x))
#define RTC_PWR(x)  UNCACHED (0x1fe27000 + (x))

/* PCIe root complex windows. */
#define PCIE_ECAM     UNCACHED (0xfe00000000)
#define PCIE_CTRL_A   UNCACHED (0xfe0800000c)
#define PCIE_CTRL_B   UNCACHED (0xfe0700001c)
#define PCIE_PHY      UNCACHED (0x1fe00590)

#define MmioOrBit32(addr, bits) \
  MmioWrite32 ((addr), MmioRead32 (addr) | (bits))
#define MmioAndBit32(addr, bits) \
  MmioWrite32 ((addr), MmioRead32 (addr) & (bits))

STATIC
VOID
EarlyPutByte (
  IN UINTN    Base,
  IN UINT8    Byte
  )
{
  UINT32  Guard;

  Guard = UART_MIRROR_GUARD;
  while ((MmioRead8 (Base + 5) & UART_LSR_THR_EMPTY) == 0) {
    if (--Guard == 0) {
      return;
    }
  }

  MmioWrite8 (Base + 0, Byte);
}

/**
  Polling character output, callable before the device tree is available.
**/
STATIC
VOID
EarlyPutString (
  IN CONST CHAR8  *String
  )
{
  while (*String != '\0') {
    /* Bounded: a UART that never reports ready must not hang the boot. */
    EarlyPutByte (UART0, (UINT8)*String);
    EarlyPutByte (UART0_MIRROR, (UINT8)*String);
    String++;
  }
}

/**
  PMON ls2k_pcie_phy_write: a0[0:15] = phy register address,
  a0[16:31] = phy data.
**/
STATIC
VOID
PciePhyWrite (
  IN UINT32  Value
  )
{
  UINT32  Guard;

  MmioWrite64 (PCIE_PHY,      (UINT64)Value | 0x100000000ULL);
  MmioWrite64 (PCIE_PHY + 32, (UINT64)Value | 0x100000000ULL);

  /*
   * Bounded.  The ported PMON code spins here forever waiting for the PHY's
   * "done" bit; on this board the bit does not come up, and the firmware sat in
   * this loop -- after the first beep and before the second, which is exactly
   * where the board went quiet.  A best-effort PHY write must not be able to
   * stop the boot.
   */
  Guard = 100000;
  while (((MmioRead32 (PCIE_PHY + 4) & (1 << 2)) == 0) && (--Guard != 0)) {
  }
}

/**
  Program one PCIe root port, faithful port of PMON ls2k_pcie0_port_conf /
  ls2k_pcie1_port_conf.  Dev is the PCI device number (9..14); Ctrl
  selects controller 0 (dev 9..12) or controller 1 (dev 13..14).
**/
STATIC
VOID
PciePortConf (
  IN UINTN  Dev,
  IN UINTN  Ctrl
  )
{
  UINTN   Cfg;
  UINTN   Bus;
  UINT32  Value;

  Cfg = PCIE_CTRL_A + (Dev << 11);
  MmioAndBit32 (Cfg, 0xfff9ffff);
  MmioOrBit32 (Cfg, 0x20000);

  Cfg = PCIE_CTRL_B + (Dev << 11);
  MmioOrBit32 (Cfg, (0x1 << 26));

  /* Root port config space behind the ECAM window (bus 0). */
  Cfg    = PCIE_ECAM + (Dev << 11);
  Value  = MmioRead32 (Cfg + 0x78);
  Value &= ~(0x7 << 12);
  Value |= 0x1000;
  MmioWrite32 (Cfg + 0x78, Value);

  /* BAR0 of the root port: internal bus MMIO window. */
  MmioWrite32 (Cfg + 0x10, (Ctrl == 0) ? 0x11000000 : 0x10000000);

  /* Internal bus control registers. */
  Bus = (Ctrl == 0) ? UNCACHED (0x11000000) : UNCACHED (0x10000000);

  Value  = MmioRead32 (Bus + 0x54);
  Value &= ~((0x7 << 18) | (0x7 << 2));
  MmioWrite32 (Bus + 0x54, Value);

  Value  = MmioRead32 (Bus + 0x58);
  Value &= ~((0x7 << 18) | (0x7 << 2));
  MmioWrite32 (Bus + 0x58, Value);

  MmioWrite32 (Bus + 0x0, 0xff204c);
}

STATIC
VOID
PcieEarlyConf (
  VOID
  )
{
  UINTN  Index;

  /* signal test pattern (PMON "pcie signal test copy") */
  MmioWrite32 (SYSCONF (0x580), 0xc2492331);
  MmioWrite32 (SYSCONF (0x5a0), 0xc2492331);
  MmioWrite32 (SYSCONF (0x584), 0xff3ff0a8);
  MmioWrite32 (SYSCONF (0x5a4), 0xff3ff0a8);
  MmioWrite32 (SYSCONF (0x588), 0x27fff);
  MmioWrite32 (SYSCONF (0x5a8), 0x27fff);

  /* PCIe PHY register programming (PMON sequence) */
  PciePhyWrite (0x4fff1002);
  PciePhyWrite (0x4fff1102);
  PciePhyWrite (0x4fff1202);
  PciePhyWrite (0x4fff1302);

  /*
   * Enable both PCIe controllers plus the DVO0/DVO1 pin output drivers.
   * The factory PMON image ORs 0x30012 here (disassembly of the backup at
   * file offset 0x15e4); writing only 0x30000 leaves the DVO pads gated off
   * and the HDMI transmitter (SII9022A on DVO0) never sees a pixel clock.
   */
  MmioOrBit32 (SYSCONF (0x430), 0x30012);

  for (Index = 9; Index <= 12; Index++) {
    PciePortConf (Index, 0);
  }

  for (Index = 13; Index <= 14; Index++) {
    PciePortConf (Index, 1);
  }
}

STATIC
VOID
SataClkConfig (
  VOID
  )
{
  /* internal reference clock (PMON: SATA_USE_EXTERNAL_CLK not defined) */
  MmioWrite32 (SYSCONF (0x454), 0x30c31cf9);
  MmioWrite32 (SYSCONF (0x450), 0xf300040d);
  MmioWrite64 (SYSCONF (0x458), 0x1403f1002ULL);
}

STATIC
VOID
GmacAndGeneralCfg (
  VOID
  )
{
  UINTN  Mux   = UNCACHED (0x1fe03800);
  UINTN  Index;

  /* Fix GMAC0 multi-function pins to enable GMAC1 */
  MmioWrite64 (Mux + 0x08, 0xffffff0000ffffffULL);

  MmioWrite32 (UNCACHED (0xfe00001800) + 0x0c, 0x0080ff08);

  /* Set the invalid BAR registers read-only */
  for (Index = 0; Index <= 0x50; Index += 8) {
    MmioWrite64 (Mux + Index, 0xff00ff0000fffff0ULL);
  }

  /* clear ACPI power button status */
  MmioOrBit32 (RTC_PWR (0x0c), 0x100);
}

/* FILE GUID of the FREEFORM file that carries the DTB; it must stay in sync
   with the FILE statement in Loongson2K1000Pkg.fdf. */
STATIC CONST EFI_GUID  mDtbFileGuid = {
  0xe1f5c2a9, 0x8b3d, 0x4c6e, { 0x9f, 0x70, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e, 0x6f }
};

/**
  Locate the DTB (RAW section of the file named mDtbFileGuid) in the firmware
  volume and copy it to the well-known RAM address. Runs after DRAM init.

  Matching on the file GUID is what makes this reliable: FVMAIN_COMPACT holds
  more than one FREEFORM file with a RAW section - the PEI APRIORI list is the
  first of them - so "first FREEFORM + RAW" copies the APRIORI GUID array and
  the device tree library then reads it as an FDT header.
**/
STATIC
UINTN
CopyDtbFromFv (
  IN EFI_PHYSICAL_ADDRESS  FvBase,
  IN EFI_PHYSICAL_ADDRESS  Destination
  )
{
  EFI_FIRMWARE_VOLUME_HEADER      *Fv;
  EFI_FIRMWARE_VOLUME_EXT_HEADER  *ExtHeader;
  EFI_FFS_FILE_HEADER             *File;
  EFI_COMMON_SECTION_HEADER       *Section;
  UINT8                           *Src;
  UINT8                           *Dst;
  UINTN                           Offset;
  UINTN                           FileSize;
  UINTN                           SectionSize;
  UINTN                           FvLength;
  UINTN                           CopySize;

  Fv       = (EFI_FIRMWARE_VOLUME_HEADER *)(UINTN)FvBase;
  FvLength = Fv->FvLength;

  if (Fv->Signature != EFI_FVH_SIGNATURE) {
    return 0;
  }

  /* The FFS chain starts behind the volume extension header, which is written
     past HeaderLength (GenFv pads the gap with a FFS pad file).  Follow the
     same rule the FV driver uses so the walk never starts inside header
     bytes. */
  if (Fv->ExtHeaderOffset != 0) {
    ExtHeader = (EFI_FIRMWARE_VOLUME_EXT_HEADER *)((UINT8 *)(UINTN)FvBase + Fv->ExtHeaderOffset);
    Offset    = Fv->ExtHeaderOffset + ExtHeader->ExtHeaderSize;
  } else {
    Offset = Fv->HeaderLength;
  }

  while (Offset + sizeof (EFI_FFS_FILE_HEADER) < FvLength) {
    Offset   = (Offset + 7) & ~(UINTN)7;
    File     = (EFI_FFS_FILE_HEADER *)((UINT8 *)(UINTN)FvBase + Offset);
    FileSize = File->Size[0] | (File->Size[1] << 8) | (File->Size[2] << 16);
    if (FileSize < sizeof (EFI_FFS_FILE_HEADER)) {
      break;
    }

    if ((File->Type == EFI_FV_FILETYPE_FREEFORM) &&
        CompareGuid (&File->Name, &mDtbFileGuid))
    {
      Section     = (EFI_COMMON_SECTION_HEADER *)(File + 1);
      SectionSize = Section->Size[0] | (Section->Size[1] << 8) | (Section->Size[2] << 16);
      if ((Section->Type == EFI_SECTION_RAW) &&
          (SectionSize > sizeof (EFI_COMMON_SECTION_HEADER)))
      {
        Src      = (UINT8 *)Section + sizeof (EFI_COMMON_SECTION_HEADER);
        CopySize = SectionSize - sizeof (EFI_COMMON_SECTION_HEADER);

        /* Only accept a real flattened device tree. */
        if ((CopySize < 8) ||
            (Src[0] != 0xd0) || (Src[1] != 0x0d) ||
            (Src[2] != 0xfe) || (Src[3] != 0xed))
        {
          break;
        }

        Dst = (UINT8 *)(UINTN)Destination;
        while (CopySize-- != 0) {
          *Dst++ = *Src++;
        }

        return SectionSize - sizeof (EFI_COMMON_SECTION_HEADER);
      }

      break;
    }

    Offset += FileSize;
  }

  return 0;
}

/**
  Post-memory SEC initialization. Called from Start.S with the stack in
  DRAM; publishes the device tree for the FDT-based library classes.
**/
VOID
EFIAPI
PostMemInit (
  VOID
  )
{
  UINTN  DtbSize;

  EarlyPutString ("LS2K1000LA SEC: DDR returned, entering C\r\n");
  PcieEarlyConf ();
  SataClkConfig ();
  GmacAndGeneralCfg ();

  DtbSize = CopyDtbFromFv (
              (EFI_PHYSICAL_ADDRESS)FixedPcdGet64 (PcdOvmfFdBaseAddress),
              (EFI_PHYSICAL_ADDRESS)FixedPcdGet64 (PcdDeviceTreeInitialBaseAddress)
              );

  LoongsonBootLogEvent (BOOTLOG_SEC_DTB, (UINT32)DtbSize);

  if (DtbSize == 0) {
    EarlyPutString ("WARNING: DTB not found in firmware volume!\r\n");
  }
}
