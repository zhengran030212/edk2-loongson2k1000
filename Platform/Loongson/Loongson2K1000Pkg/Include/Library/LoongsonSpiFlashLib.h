/** @file W25Q32 command-mode access from RAM. SPDX-License-Identifier: BSD-2-Clause-Patent **/
#ifndef LOONGSON_SPI_FLASH_LIB_H_
#define LOONGSON_SPI_FLASH_LIB_H_
#include <Uefi/UefiBaseType.h>

EFI_STATUS
LsSpiRead (IN UINTN Base, IN UINT32 Offset, OUT VOID *Buffer, IN UINTN Size);

EFI_STATUS
LsSpiProgramPage (IN UINTN Base, IN UINT32 Offset, IN CONST UINT8 *Buffer, IN UINTN Size);

EFI_STATUS
LsSpiEraseSector (IN UINTN Base, IN UINT32 Offset);

#endif
