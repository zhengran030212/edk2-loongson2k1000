/** @file
  Load the compressed DXE firmware volume and the variable-store mirror
  after DRAM is available. The reset window exposes only the first MiB.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <PiPei.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/LoongsonSpiFlashLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/PeiServicesLib.h>

EFI_STATUS
EFIAPI
LoadSpiVolumes (
  IN EFI_PEI_FILE_HANDLE FileHandle,
  IN CONST EFI_PEI_SERVICES **PeiServices
  )
{
  EFI_STATUS Status;
  EFI_FIRMWARE_VOLUME_HEADER Header;
  EFI_FIRMWARE_VOLUME_HEADER *Volume;
  UINT32 FlashOffset;
  UINT32 Size;
  UINTN  Spi;

  Status = PeiServicesRegisterForShadow (FileHandle);
  if (Status == EFI_SUCCESS) {
    return EFI_SUCCESS;
  }

  if (Status != EFI_ALREADY_STARTED) {
    return Status;
  }

  /* The second invocation runs from DDR, including the linked SPI library. */
  Spi = FixedPcdGet32 (PcdLoongsonSpiControllerBase);
  FlashOffset = FixedPcdGet32 (PcdDxeStoreOffset);
  Status = LsSpiRead (Spi, FlashOffset, &Header, sizeof (Header));
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "LS2K: SPI DXE header read: %r\n", Status));
    return Status;
  }

  if ((Header.Signature != EFI_FVH_SIGNATURE) ||
      (Header.FvLength > FixedPcdGet32 (PcdDxeStoreSize)) ||
      (Header.HeaderLength < sizeof (Header)) || ((Header.HeaderLength & 1) != 0) ||
      (Header.FvLength < Header.HeaderLength)) {
    DEBUG ((DEBUG_ERROR, "LS2K: invalid SPI DXE container at %x\n", FlashOffset));
    return EFI_VOLUME_CORRUPTED;
  }

  Size = (UINT32)Header.FvLength;
  Volume = AllocatePages (EFI_SIZE_TO_PAGES (Size));
  if (Volume == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = LsSpiRead (Spi, FlashOffset, Volume, Size);
  if (!EFI_ERROR (Status) &&
      ((Volume->HeaderLength != Header.HeaderLength) || (Volume->FvLength != Size) ||
       (Volume->Signature != EFI_FVH_SIGNATURE) ||
       (CalculateSum16 ((UINT16 *)Volume, Header.HeaderLength) != 0))) {
    Status = EFI_VOLUME_CORRUPTED;
  }

  if (!EFI_ERROR (Status)) {
    Status = LsSpiRead (Spi, FixedPcdGet32 (PcdLoongsonSpiNorVarStoreOffset),
               (VOID *)(UINTN)FixedPcdGet64 (PcdFlashNvStorageVariableBase64),
               FixedPcdGet32 (PcdLoongsonSpiNorVarStoreSize));
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "LS2K: SPI firmware read failed: %r\n", Status));
    FreePages (Volume, EFI_SIZE_TO_PAGES (Size));
    return Status;
  }

  DEBUG ((DEBUG_INFO, "LS2K: read DXE FV from SPI offset 0x%x (%u bytes)\n", FlashOffset, Size));
  PeiServicesInstallFvInfoPpi (NULL, Volume, Size, NULL, NULL);
  return EFI_SUCCESS;
}
