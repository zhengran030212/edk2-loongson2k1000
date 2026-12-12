/** @file  Read the LS2K1000LA junction-temperature sample for setup.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/Loongson2K1000.h>
#include <ModernUi/ModernUiHardwareHealthData.h>

EFI_STATUS
EFIAPI
ModernUiHardwareHealthDataGetSummary (
  OUT MODERN_UI_HARDWARE_HEALTH_SUMMARY *Summary
  )
{
  if (Summary == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  ZeroMem (Summary, sizeof (*Summary));

  // Table 8-1: overflow in bit 4, sample in bits 39:32, offset 100 C.
  // A read leaves the thermal interrupt status and trip points untouched.
  UINT64 Sample = MmioRead64 (LS_MMIO_UNCACHED (0x1fe01510));
  INT16 Degrees = (INT16)((Sample >> 32) & 0xff) - 100;
  if (((Sample & BIT4) != 0) || (Degrees < -40) || (Degrees > 125)) {
    return EFI_NOT_READY;
  }

  MODERN_UI_HARDWARE_HEALTH_SENSOR *Sensor = &Summary->Sensors[0];
  StrCpyS (Summary->ProviderName, ARRAY_SIZE (Summary->ProviderName), L"LS2K1000LA");
  StrCpyS (Sensor->Name, ARRAY_SIZE (Sensor->Name), L"CPU");
  StrCpyS (Sensor->Unit, ARRAY_SIZE (Sensor->Unit), L"C");
  Sensor->Type = ModernUiHardwareSensorTemperature;
  Sensor->CurrentValue = Degrees;
  // Setup obtains one sample per snapshot. Leave the history empty.
  Summary->SensorCount = 1;
  return EFI_SUCCESS;
}
