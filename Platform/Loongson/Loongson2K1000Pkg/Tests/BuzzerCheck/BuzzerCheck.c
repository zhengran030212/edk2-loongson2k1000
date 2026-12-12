/** @file
  One listening pass on the LS2K1000LA Education Board. No persistent settings.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Guid/Fdt.h>
#include <Library/FdtLib.h>
#include <Library/LoongsonBootLog.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

STATIC CONST UINTN  mFrequency[] = { 2000, 2400, 2700, 3000, 4000 };

EFI_STATUS
EFIAPI
UefiMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  VOID        *Fdt;
  EFI_STATUS  Status;
  UINTN       Index;

  Status = EfiGetSystemConfigurationTable (&gFdtTableGuid, &Fdt);
  if (EFI_ERROR (Status) || (Fdt == NULL) || (FdtCheckHeader (Fdt) != 0) ||
      (FdtStringListSearch (Fdt, 0, "compatible", "loongson,ls2k1000-edu") < 0)) {
    Print (L"BuzzerCheck requires an LS2K1000LA Education Board device tree.\r\n");
    return EFI_UNSUPPORTED;
  }

  Print (L"BUZZER CHECK  |  Compare five 200 ms tones. Note the strongest one.\r\n");
  for (Index = 0; Index < ARRAY_SIZE (mFrequency); ++Index) {
    gBS->Stall (800000);
    Print (L"TONE %u/%u  %u Hz\r\n", Index + 1, ARRAY_SIZE (mFrequency), mFrequency[Index]);
    if (!LoongsonBeepProbe (mFrequency[Index])) {
      Print (L"BUZZER SKIPPED  |  Check SDIO mux and constant counter.\r\n");
      return EFI_NOT_READY;
    }
  }

  Print (L"BUZZER DONE  |  Five GPIO sequences completed. No settings saved.\r\n");
  gBS->Stall (1000000);
  return EFI_SUCCESS;
}
