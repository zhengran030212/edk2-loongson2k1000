/** @file
  NOR flash platform description for Loongson 2K1000LA.

  VirtNorFlashDxe expects the FVB headers at a CPU-readable address.
  The board backend mirrors the W25Q32 tail in reserved DDR.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>
#include <Library/DebugLib.h>
#include <Library/PcdLib.h>
#include <Library/VirtNorFlashPlatformLib.h>

STATIC VIRT_NOR_FLASH_DESCRIPTION  mNorFlashDevice =
{
  0,             /* DeviceBaseAddress, filled at runtime */
  0,             /* RegionBaseAddress, filled at runtime */
  0,             /* Size, filled at runtime */
  0x1000         /* BlockSize, 4K SPI sectors */
};

EFI_STATUS
VirtNorFlashPlatformInitialization (
  VOID
  )
{
  return EFI_SUCCESS;
}

EFI_STATUS
VirtNorFlashPlatformGetDevices (
  OUT VIRT_NOR_FLASH_DESCRIPTION  **NorFlashDescriptions,
  OUT UINT32                      *Count
  )
{
  UINTN  FlashBase;

  FlashBase = (UINTN)FixedPcdGet64 (PcdFlashNvStorageVariableBase64);

  mNorFlashDevice.DeviceBaseAddress = FlashBase;
  mNorFlashDevice.RegionBaseAddress = FlashBase;
  mNorFlashDevice.Size              = FixedPcdGet32 (PcdLoongsonSpiNorVarStoreSize);

  *NorFlashDescriptions = &mNorFlashDevice;
  *Count                = 1;

  return EFI_SUCCESS;
}
