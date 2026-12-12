/** @file
  Education Pi EFI memory diagnostic. Only pages allocated by this app are tested.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>

#define BLOCK_BYTES  SIZE_4MB
#define BLOCK_PAGES  EFI_SIZE_TO_PAGES (BLOCK_BYTES)
#define MAX_BLOCKS   (SIZE_2GB / BLOCK_BYTES)

STATIC EFI_PHYSICAL_ADDRESS  mBlocks[MAX_BLOCKS];
STATIC UINTN                 mCount;
STATIC EFI_MEMORY_DESCRIPTOR mMap[1024];
STATIC UINTN                 mMapSize;
STATIC UINTN                 mStride;

STATIC
VOID
Report (
  IN CONST CHAR8  *Format,
  ...
  )
{
  CHAR8    Line[160];
  VA_LIST  Args;
  UINTN    Length;

  VA_START (Args, Format);
  Length = AsciiVSPrint (Line, sizeof (Line), Format, Args);
  VA_END (Args);
  SerialPortWrite ((UINT8 *)Line, Length);
}

// The firmware may append fields to each descriptor. Use the returned
// stride, and reserve only complete conventional blocks with AllocateAddress.
STATIC
BOOLEAN
IsConventionalBlock (
  IN EFI_PHYSICAL_ADDRESS  Start
  )
{
  UINTN                  Offset;
  EFI_MEMORY_DESCRIPTOR  *Entry;

  for (Offset = 0; Offset < mMapSize; Offset += mStride) {
    Entry = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)mMap + Offset);
    if ((Entry->Type == EfiConventionalMemory) &&
        (Start >= Entry->PhysicalStart) &&
        (EFI_SIZE_TO_PAGES (Start - Entry->PhysicalStart) + BLOCK_PAGES <= Entry->NumberOfPages)) {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
UINTN
ReserveRange (
  IN EFI_PHYSICAL_ADDRESS  Start,
  IN EFI_PHYSICAL_ADDRESS  Limit
  )
{
  UINTN                 InitialCount;
  EFI_PHYSICAL_ADDRESS  Address;
  EFI_STATUS            Status;

  InitialCount = mCount;
  for (; (Start + BLOCK_BYTES <= Limit) && (mCount < MAX_BLOCKS); Start += BLOCK_BYTES) {
    if (!IsConventionalBlock (Start)) {
      continue;
    }

    Address = Start;
    Status = gBS->AllocatePages (AllocateAddress, EfiLoaderData, BLOCK_PAGES, &Address);
    if (!EFI_ERROR (Status)) {
      mBlocks[mCount++] = Address;
    }
  }
  return (mCount - InitialCount) * (BLOCK_BYTES / SIZE_1MB);
}

STATIC
EFI_STATUS
CheckPass (
  IN UINT64  Pattern
  )
{
  UINTN            Block;
  UINTN            Index;
  UINT64           Expected;
  UINT64           Observed;
  volatile UINT64  *Words;

  // Fill all allocations before reading any block. An aliased block must
  // fail even when its individual words can be written and read back.
  for (Block = 0; Block < mCount; ++Block) {
    Words = (volatile UINT64 *)(UINTN)mBlocks[Block];
    for (Index = 0; Index < BLOCK_BYTES / sizeof (*Words); ++Index) {
      Words[Index] = Pattern ^ (UINTN)&Words[Index];
    }
  }
  MemoryFence ();
  for (Block = 0; Block < mCount; ++Block) {
    Words = (volatile UINT64 *)(UINTN)mBlocks[Block];
    for (Index = 0; Index < BLOCK_BYTES / sizeof (*Words); ++Index) {
      Expected = Pattern ^ (UINTN)&Words[Index];
      Observed = Words[Index];
      if (Observed != Expected) {
        Report ("DDRTEST FAIL address=%016lx expected=%016lx observed=%016lx\r\n",
                (UINT64)(UINTN)&Words[Index], Expected, Observed);
        return EFI_DEVICE_ERROR;
      }
    }
  }
  Report ("DDRTEST verified seed=%016lx\r\n", Pattern);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
UefiMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  UINTN       Low;
  UINTN       High;
  EFI_STATUS  Result;
  EFI_STATUS  Status;
  UINT64      Pattern;
  UINTN       Key;
  UINT32      Version;

  // Keep a static buffer so obtaining the snapshot does not alter the map.
  // AllocatePages below remains authoritative if the map subsequently changes.
  mMapSize = sizeof (mMap);
  Status = gBS->GetMemoryMap (&mMapSize, mMap, &Key, &mStride, &Version);
  if (EFI_ERROR (Status) || (mStride < sizeof (*mMap)) || (mMapSize % mStride != 0)) {
    Report ("DDRTEST FAIL invalid memory map, status=%r\r\n", Status);
    return EFI_ERROR (Status) ? Status : EFI_COMPROMISED_DATA;
  }

  // Exclude the firmware's low scratch area and variable mirror. PEI and
  // DXE own the allocation map and refuse blocks containing live pages.
  Low = ReserveRange (SIZE_16MB, 0x0e000000);
  High = ReserveRange (0x90000000, 0x100000000ULL);
  Report ("DDRTEST allocated low=%u MiB high=%u MiB\r\n", (UINT32)Low, (UINT32)High);
  Result = EFI_OUT_OF_RESOURCES;
  if ((Low != 0) && (High != 0)) {
    Pattern = 0x55aa33cc0ff0a55aULL;
    Result = CheckPass (Pattern);
    if (!EFI_ERROR (Result)) {
      Result = CheckPass (~Pattern);
    }
  }

  while (mCount > 0) {
    Status = gBS->FreePages (mBlocks[--mCount], BLOCK_PAGES);
    if (EFI_ERROR (Status)) {
      Result = Status;
    }
  }
  Report ("DDRTEST %a %u MiB, two passes, status=%r\r\n",
          EFI_ERROR (Result) ? "FAIL" : "PASS", (UINT32)(Low + High), Result);
  return Result;
}
