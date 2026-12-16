/** @file
  Hand over the Education Pi console and integrated PCI devices to the OS.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Guid/Fdt.h>
#include <IndustryStandard/Pci22.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/FdtLib.h>
#include <Library/PciLib.h>
#include <Library/UefiLib.h>
#include "OsHandoff.h"

/**
  These integrated functions power up with PCI_INTERRUPT_PIN == 0. Linux
  pci_assign_irq() skips the host's map_irq callback entirely for pin zero,
  even if the function has an interrupts-extended entry in the device tree.

  The LS2K1000LA header write masks are set up in GmacAndGeneralCfg(). Use
  the Loongson function-to-pin convention, 1 + (function & 3). Only supply
  a missing pin. Interrupt routing remains in the DT, and Linux assigns
  the IRQ line. Do not program an OS-specific IRQ number in firmware.
**/
VOID
PlatformSetIntegratedInterruptPins (
  VOID
  )
{
  STATIC CONST struct {
    UINT32    VendorDevice;
    UINT8     Device;
    UINT8     Function;
  } Controllers[] = {
    { 0x7A140014, 4, 1 }, // EHCI
    { 0x7A240014, 4, 2 }, // OHCI
    { 0x7A080014, 8, 0 }  // AHCI
  };
  UINTN  Index;
  UINTN  Address;
  UINT8  Pin;

  for (Index = 0; Index < ARRAY_SIZE (Controllers); Index++) {
    Address = PCI_LIB_ADDRESS (0, Controllers[Index].Device, Controllers[Index].Function, 0);
    if ((PciRead32 (Address) != Controllers[Index].VendorDevice) ||
        (PciRead8 (Address + PCI_INT_PIN_OFFSET) != 0)) {
      continue;
    }

    Pin = 1 + (Controllers[Index].Function & 3);
    PciWrite8 (Address + PCI_INT_PIN_OFFSET, Pin);
    if (PciRead8 (Address + PCI_INT_PIN_OFFSET) != Pin) {
      DEBUG ((DEBUG_WARN, "%a: INTx pin unavailable on 00:%02x.%x\n",
              __func__, Controllers[Index].Device, Controllers[Index].Function));
    }
  }
}

/**
  The board DTS carries a serial default for headless boots. Once the real
  onboard GOP and text console are connected, let the OS choose its local
  console. Keep both UART nodes, EFI serial I/O and explicit console= options.
**/
VOID
PlatformPreferLocalOsConsole (
  IN CONST EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop
  )
{
  STATIC CONST CHAR8  BoardDefault[] = "serial1:115200n8";
  EFI_STATUS          Status;
  VOID                *Fdt;
  INT32               Chosen;
  INT32               Size;
  CONST VOID          *Path;

  if ((Gop == NULL) || (Gop->Mode == NULL) || (Gop->Mode->Info == NULL) ||
      (Gop->Mode->Mode >= Gop->Mode->MaxMode) ||
      (Gop->Mode->Info->PixelFormat >= PixelBltOnly) ||
      (Gop->Mode->FrameBufferBase == 0) || (Gop->Mode->FrameBufferSize == 0)) {
    return;
  }

  Status = EfiGetSystemConfigurationTable (&gFdtTableGuid, &Fdt);
  if (EFI_ERROR (Status) || (Fdt == NULL) || (FdtCheckHeader (Fdt) != 0)) {
    return;
  }

  Chosen = FdtPathOffset (Fdt, "/chosen");
  if (Chosen < 0) {
    return;
  }

  Path = FdtGetProp (Fdt, Chosen, "stdout-path", &Size);
  if ((Path != NULL) && (Size == sizeof (BoardDefault)) &&
      (CompareMem (Path, BoardDefault, sizeof (BoardDefault)) == 0)) {
    if (FdtDelProp (Fdt, Chosen, "stdout-path") != 0) {
      DEBUG ((DEBUG_WARN, "%a: keeping serial console\n", __func__));
    }
  }
}
