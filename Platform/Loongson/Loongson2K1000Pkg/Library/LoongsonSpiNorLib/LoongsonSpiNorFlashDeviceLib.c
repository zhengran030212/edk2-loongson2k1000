/** @file
  Back the runtime FVB mapping with the W25Q32 variable sectors. The protocol
  passes virtual addresses after SetVirtualAddressMap. Translate relative to
  the supplied device base, and refresh the mirror from the physical chip.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/LoongsonSpiFlashLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeLib.h>
#include <Library/VirtNorFlashDeviceLib.h>

STATIC VOID       *mSpi;
STATIC EFI_EVENT  mVirtualChange;

STATIC VOID EFIAPI
VirtualChange (IN EFI_EVENT Event, IN VOID *Context)
{
  EfiConvertPointer (0, &mSpi);
}

EFI_STATUS EFIAPI
SpiRuntimeConstructor (IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_STATUS Status;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR Descriptor;
  EFI_PHYSICAL_ADDRESS Page;

  mSpi = (VOID *)(UINTN)FixedPcdGet32 (PcdLoongsonSpiControllerBase);
  Page = (UINTN)mSpi & ~(EFI_PHYSICAL_ADDRESS)EFI_PAGE_MASK;
  Status = gDS->GetMemorySpaceDescriptor (Page, &Descriptor);
  if (!EFI_ERROR (Status)) {
    Status = gDS->SetMemorySpaceAttributes (Page, EFI_PAGE_SIZE,
                 Descriptor.Attributes | EFI_MEMORY_UC | EFI_MEMORY_RUNTIME);
  }
  if (!EFI_ERROR (Status)) {
    Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, VirtualChange, NULL,
                    &gEfiEventVirtualAddressChangeGuid, &mVirtualChange);
  }
  return Status;
}

STATIC BOOLEAN
InStore (UINTN Base, UINTN Address, UINTN Count)
{
  UINTN Limit;
  Limit = FixedPcdGet32 (PcdLoongsonSpiNorVarStoreSize);
  return (Address >= Base) && (Address - Base <= Limit) && (Count <= Limit - (Address - Base));
}

STATIC UINT32
ChipOffset (UINTN Base, UINTN Address)
{
  return FixedPcdGet32 (PcdLoongsonSpiNorVarStoreOffset) + (UINT32)(Address - Base);
}

STATIC EFI_STATUS
Program (UINTN Base, UINTN Address, CONST UINT8 *Bytes, UINTN *Count)
{
  EFI_STATUS Status;
  EFI_STATUS ReadStatus;
  UINT32 Offset;
  UINTN Remaining;
  UINTN Chunk;
  UINT8 Expected[256];

  Remaining = *Count;
  *Count = 0;
  if (!InStore (Base, Address, Remaining)) {
    return EFI_INVALID_PARAMETER;
  }
  while (Remaining != 0) {
    Offset = ChipOffset (Base, Address);
    Chunk = MIN (Remaining, sizeof (Expected) - (Offset % sizeof (Expected)));
    CopyMem (Expected, Bytes, Chunk);
    Status = LsSpiProgramPage ((UINTN)mSpi, Offset, Expected, Chunk);
    ReadStatus = LsSpiRead ((UINTN)mSpi, Offset, (VOID *)Address, Chunk);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    if (EFI_ERROR (ReadStatus)) {
      return ReadStatus;
    }
    if (CompareMem ((VOID *)Address, Expected, Chunk) != 0) {
      return EFI_DEVICE_ERROR;
    }
    *Count += Chunk;
    Remaining -= Chunk;
    Address += Chunk;
    Bytes += Chunk;
  }
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI
NorFlashEraseSingleBlock (IN UINTN DeviceBaseAddress, IN UINTN BlockAddress)
{
  EFI_STATUS Status;
  EFI_STATUS ReadStatus;
  UINT32 Offset;

  if (!InStore (DeviceBaseAddress, BlockAddress, SIZE_4KB) ||
      (((BlockAddress - DeviceBaseAddress) % SIZE_4KB) != 0)) {
    return EFI_INVALID_PARAMETER;
  }
  Offset = ChipOffset (DeviceBaseAddress, BlockAddress);
  Status = LsSpiEraseSector ((UINTN)mSpi, Offset);
  ReadStatus = LsSpiRead ((UINTN)mSpi, Offset, (VOID *)BlockAddress, SIZE_4KB);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (EFI_ERROR (ReadStatus)) {
    return ReadStatus;
  }
  for (UINTN Index = 0; Index < SIZE_4KB; ++Index) {
    if (((UINT8 *)BlockAddress)[Index] != 0xff) {
      return EFI_DEVICE_ERROR;
    }
  }
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI
NorFlashReadBlocks (IN UINTN Base, IN UINTN Region, IN EFI_LBA Lba, IN EFI_LBA Last,
  IN UINT32 BlockSize, IN UINTN Size, OUT VOID *Buffer)
{
  UINTN Address;
  if ((Lba > Last) || (BlockSize != SIZE_4KB) ||
      (Lba >= FixedPcdGet32 (PcdLoongsonSpiNorVarStoreSize) / BlockSize)) {
    return EFI_INVALID_PARAMETER;
  }
  Address = GET_NOR_BLOCK_ADDRESS (Region, Lba, BlockSize);
  if (!InStore (Base, Address, Size)) {
    return EFI_INVALID_PARAMETER;
  }
  CopyMem (Buffer, (VOID *)Address, Size);
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI
NorFlashRead (IN UINTN Base, IN UINTN Region, IN EFI_LBA Lba, IN UINT32 BlockSize,
  IN UINTN RegionSize, IN UINTN Offset, IN UINTN Size, OUT VOID *Buffer)
{
  UINTN Address;
  if ((BlockSize != SIZE_4KB) || (Lba >= RegionSize / BlockSize) ||
      (Offset > BlockSize) || (Size > BlockSize - Offset)) {
    return EFI_INVALID_PARAMETER;
  }
  Address = GET_NOR_BLOCK_ADDRESS (Region, Lba, BlockSize) + Offset;
  if (!InStore (Base, Address, Size)) {
    return EFI_INVALID_PARAMETER;
  }
  CopyMem (Buffer, (VOID *)Address, Size);
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI
NorFlashWriteSingleBlock (IN UINTN Base, IN UINTN Region, IN EFI_LBA Lba,
  IN UINT32 Last, IN UINT32 BlockSize, IN UINTN RegionSize, IN UINTN Offset,
  IN OUT UINTN *Count, IN UINT8 *Buffer, IN VOID *ShadowBuffer)
{
  UINTN Block;
  UINTN Size;
  UINTN Index;
  EFI_STATUS Status;

  if ((BlockSize != SIZE_4KB) || (Lba > Last) || (Lba >= RegionSize / BlockSize) ||
      (Offset >= BlockSize) || (*Count > BlockSize - Offset)) {
    return EFI_INVALID_PARAMETER;
  }
  Block = GET_NOR_BLOCK_ADDRESS (Region, Lba, BlockSize);
  if (!InStore (Base, Block, BlockSize)) {
    return EFI_INVALID_PARAMETER;
  }
  for (Index = 0; Index < *Count; ++Index) {
    if ((Buffer[Index] & ~((UINT8 *)Block)[Offset + Index]) != 0) {
      if (ShadowBuffer == NULL) {
        return EFI_INVALID_PARAMETER;
      }
      CopyMem (ShadowBuffer, (VOID *)Block, BlockSize);
      CopyMem ((UINT8 *)ShadowBuffer + Offset, Buffer, *Count);
      Status = NorFlashEraseSingleBlock (Base, Block);
      if (!EFI_ERROR (Status)) {
        Size = BlockSize;
        Status = Program (Base, Block, ShadowBuffer, &Size);
      }
      if (EFI_ERROR (Status)) {
        *Count = 0;
      }
      return Status;
    }
  }
  return Program (Base, Block + Offset, Buffer, Count);
}

EFI_STATUS EFIAPI
NorFlashWriteBlocks (IN UINTN Base, IN UINTN Region, IN EFI_LBA Lba, IN EFI_LBA Last,
  IN UINT32 BlockSize, IN UINTN Size, IN VOID *Buffer)
{
  if ((BlockSize != SIZE_4KB) || (Lba > Last) ||
      (Lba >= FixedPcdGet32 (PcdLoongsonSpiNorVarStoreSize) / BlockSize)) {
    return EFI_INVALID_PARAMETER;
  }
  return Program (Base, GET_NOR_BLOCK_ADDRESS (Region, Lba, BlockSize), Buffer, &Size);
}

EFI_STATUS EFIAPI
NorFlashUnlockSingleBlockIfNecessary (IN UINTN Base, IN UINTN Block)
{
  return InStore (Base, Block, SIZE_4KB) ? EFI_SUCCESS : EFI_INVALID_PARAMETER;
}

EFI_STATUS EFIAPI
NorFlashUnlockAndEraseSingleBlock (IN UINTN Base, IN UINTN Block)
{
  return NorFlashEraseSingleBlock (Base, Block);
}

EFI_STATUS EFIAPI
NorFlashWriteSingleWord (IN UINTN Base, IN UINTN Address, IN UINT32 Data)
{
  UINTN Size = sizeof (Data);
  return Program (Base, Address, (UINT8 *)&Data, &Size);
}

EFI_STATUS EFIAPI
NorFlashWriteBuffer (IN UINTN Base, IN UINTN Address, IN UINTN Size, IN UINT32 *Buffer)
{
  return Program (Base, Address, (UINT8 *)Buffer, &Size);
}

EFI_STATUS EFIAPI
NorFlashWriteFullBlock (IN UINTN Base, IN UINTN Region, IN EFI_LBA Lba,
  IN UINT32 *Buffer, IN UINT32 BlockSizeInWords)
{
  UINTN Size = SIZE_4KB;
  if ((BlockSizeInWords != Size / sizeof (UINT32)) ||
      (Lba >= FixedPcdGet32 (PcdLoongsonSpiNorVarStoreSize) / Size)) {
    return EFI_INVALID_PARAMETER;
  }
  return Program (Base, GET_NOR_BLOCK_ADDRESS (Region, Lba, Size), (UINT8 *)Buffer, &Size);
}

EFI_STATUS EFIAPI
NorFlashReset (IN UINTN DeviceBaseAddress)
{
  /* Operations restore XIP mode and release CS before they return. */
  return EFI_SUCCESS;
}
