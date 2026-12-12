/** @file
  LS2K1000LA SPI master access to the W25Q32. Code, data and stack must be
  in RAM while PARAM.memory_en is clear (processor manual 10.5.3).

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Library/BaseLib.h>
#include <Library/IoLib.h>
#include <Library/LoongsonSpiFlashLib.h>

#define SPCR    0
#define SPSR    1
#define FIFO    2
#define SPER    3
#define PARAM   4
#define SOFTCS  5
#define TIMING  6
#define CS_LOW  0x01
#define CS_HIGH 0x11
#define FLASH_SIZE  SIZE_4MB
#define SECTOR_SIZE SIZE_4KB
#define PAGE_BYTES  256

typedef struct {
  BOOLEAN Interrupts;
  UINT8   Control;
  UINT8   Extended;
  UINT8   Parameter;
  UINT8   Select;
  UINT8   Timing;
} SPI_STATE;

STATIC VOID
Begin (UINTN Base, SPI_STATE *State)
{
  State->Interrupts = SaveAndDisableInterrupts ();
  State->Control    = MmioRead8 (Base + SPCR);
  State->Extended   = MmioRead8 (Base + SPER);
  State->Parameter  = MmioRead8 (Base + PARAM);
  State->Select     = MmioRead8 (Base + SOFTCS);
  State->Timing     = MmioRead8 (Base + TIMING);

  MmioWrite8 (Base + SOFTCS, CS_HIGH);
  MmioWrite8 (Base + PARAM, State->Parameter & ~BIT0);
  MmioWrite8 (Base + SPCR, 0);
  MmioWrite8 (Base + SPSR, 0xc0);
  MmioWrite8 (Base + SPER, 0x04);
  MmioWrite8 (Base + TIMING, 0x01);
  MmioWrite8 (Base + SPCR, 0x51);
}

STATIC VOID
End (UINTN Base, CONST SPI_STATE *State)
{
  MmioWrite8 (Base + SOFTCS, CS_HIGH);
  MmioWrite8 (Base + SPCR, 0);
  MmioWrite8 (Base + SPER, State->Extended);
  MmioWrite8 (Base + TIMING, State->Timing);
  MmioWrite8 (Base + SPCR, State->Control);
  MmioWrite8 (Base + PARAM, State->Parameter);
  MmioWrite8 (Base + SOFTCS, State->Select);
  SetInterruptState (State->Interrupts);
}

STATIC EFI_STATUS
Transfer (UINTN Base, UINT8 Out, UINT8 *In)
{
  UINTN Poll;
  MmioWrite8 (Base + FIFO, Out);
  for (Poll = 0; Poll < 100000; ++Poll) {
    if ((MmioRead8 (Base + SPSR) & BIT0) == 0) {
      *In = MmioRead8 (Base + FIFO);
      return EFI_SUCCESS;
    }
  }

  return EFI_TIMEOUT;
}

STATIC EFI_STATUS
AddressCommand (UINTN Base, UINT8 Command, UINT32 Offset)
{
  UINT8 Header[4];
  UINT8 Discard;
  UINTN Index;
  EFI_STATUS Status;

  Header[0] = Command;
  Header[1] = (UINT8)(Offset >> 16);
  Header[2] = (UINT8)(Offset >> 8);
  Header[3] = (UINT8)Offset;
  MmioWrite8 (Base + SOFTCS, CS_LOW);
  for (Index = 0; Index < sizeof (Header); ++Index) {
    Status = Transfer (Base, Header[Index], &Discard);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  return EFI_SUCCESS;
}

EFI_STATUS
LsSpiRead (UINTN Base, UINT32 Offset, VOID *Buffer, UINTN Size)
{
  SPI_STATE State;
  EFI_STATUS Status;
  UINTN Index;
  UINT8 *Bytes;

  if ((Buffer == NULL) || (Offset > FLASH_SIZE) || (Size > FLASH_SIZE - Offset)) {
    return EFI_INVALID_PARAMETER;
  }

  Bytes = Buffer;
  Begin (Base, &State);
  Status = AddressCommand (Base, 0x03, Offset);
  for (Index = 0; !EFI_ERROR (Status) && (Index < Size); ++Index) {
    Status = Transfer (Base, 0xff, &Bytes[Index]);
  }

  End (Base, &State);
  return Status;
}

STATIC EFI_STATUS
ReadStatus (UINTN Base, UINT8 *Value)
{
  EFI_STATUS Status;
  UINT8 Discard;
  MmioWrite8 (Base + SOFTCS, CS_LOW);
  Status = Transfer (Base, 0x05, &Discard);
  if (!EFI_ERROR (Status)) {
    Status = Transfer (Base, 0xff, Value);
  }

  MmioWrite8 (Base + SOFTCS, CS_HIGH);
  return Status;
}

STATIC EFI_STATUS
Modify (UINTN Base, UINT8 Command, UINT32 Offset, CONST UINT8 *Bytes, UINTN Size)
{
  SPI_STATE State;
  EFI_STATUS Status;
  UINT8 Value;
  UINTN Index;

  Begin (Base, &State);
  MmioWrite8 (Base + SOFTCS, CS_LOW);
  Status = Transfer (Base, 0x06, &Value); /* WREN */
  MmioWrite8 (Base + SOFTCS, CS_HIGH);
  if (!EFI_ERROR (Status)) {
    Status = ReadStatus (Base, &Value);
    if (!EFI_ERROR (Status) && ((Value & BIT1) == 0)) {
      Status = EFI_WRITE_PROTECTED;
    }
  }

  if (!EFI_ERROR (Status)) {
    Status = AddressCommand (Base, Command, Offset);
    for (Index = 0; !EFI_ERROR (Status) && (Index < Size); ++Index) {
      Status = Transfer (Base, Bytes[Index], &Value);
    }

    MmioWrite8 (Base + SOFTCS, CS_HIGH);
  }

  if (!EFI_ERROR (Status)) {
    for (Index = 0; Index < 1000000; ++Index) {
      Status = ReadStatus (Base, &Value);
      if (EFI_ERROR (Status) || ((Value & BIT0) == 0)) {
        break;
      }
    }

    if (Index == 1000000) {
      Status = EFI_TIMEOUT;
    }
  }

  End (Base, &State);
  return Status;
}

EFI_STATUS
LsSpiProgramPage (UINTN Base, UINT32 Offset, CONST UINT8 *Buffer, UINTN Size)
{
  if ((Buffer == NULL) || (Size == 0) || (Offset >= FLASH_SIZE) ||
      (Size > PAGE_BYTES - (Offset % PAGE_BYTES))) {
    return EFI_INVALID_PARAMETER;
  }

  return Modify (Base, 0x02, Offset, Buffer, Size);
}

EFI_STATUS
LsSpiEraseSector (UINTN Base, UINT32 Offset)
{
  if ((Offset >= FLASH_SIZE) || ((Offset % SECTOR_SIZE) != 0)) {
    return EFI_INVALID_PARAMETER;
  }

  return Modify (Base, 0x20, Offset, NULL, 0);
}
