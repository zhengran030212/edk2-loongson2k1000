/** @file  Check the active board GOP through its public UEFI protocol.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <ModernUi/ModernUiHardwareHealthData.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/PciIo.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootServicesTableLib.h>

STATIC EFI_STATUS CheckMode (EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop, UINT32 Number)
{
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color = { 0x57, 0x36, 0xa2, 0 };
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Read = { 0 };
  UINTN Size;
  EFI_STATUS Status = Gop->QueryMode (Gop, Number, &Size, &Info);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  UINT32 Width = Info->HorizontalResolution;
  UINT32 Height = Info->VerticalResolution;
  UINT32 Pitch = Info->PixelsPerScanLine;
  FreePool (Info);
  Status = Gop->SetMode (Gop, Number);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if ((Size < sizeof (*Info)) || (Width < 2) || (Height < 2) || (Pitch < Width) ||
      (Gop->Mode->Mode != Number) || (Gop->Mode->Info->PixelsPerScanLine != Pitch) ||
      (Gop->Mode->FrameBufferSize != (UINTN)Pitch * Height * sizeof (Color))) {
    return EFI_COMPROMISED_DATA;
  }
  UINT32 *Pixels = (UINT32 *)(UINTN)Gop->Mode->FrameBufferBase;
  UINTN Last = (UINTN)(Height - 1) * Pitch + Width - 1;
  if ((Pixels[0] != 0) || (Pixels[Last] != 0)) {
    return EFI_DEVICE_ERROR;
  }
  Status = Gop->Blt (Gop, &Color, EfiBltVideoFill, 0, 0, Width - 1, Height - 1, 1, 1, 0);
  if (EFI_ERROR (Status) || (Pixels[Last] != 0x00a23657)) {
    return EFI_DEVICE_ERROR;
  }
  Status = Gop->Blt (Gop, NULL, EfiBltVideoToVideo, Width - 1, Height - 1, 0, 0, 1, 1, 0);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = Gop->Blt (Gop, &Read, EfiBltVideoToBltBuffer, 0, 0, 0, 0, 1, 1, 0);
  if (EFI_ERROR (Status) || (CompareMem (&Read, &Color, sizeof (Read)) != 0) ||
      (Gop->Blt (Gop, &Color, EfiBltBufferToVideo, 0, 0, Width, Height - 1, 1, 1, 0) != EFI_INVALID_PARAMETER) ||
      (Gop->Blt (Gop, &Read, EfiBltVideoToBltBuffer, MAX_UINTN, 0, 0, 0, 1, 1, 0) != EFI_INVALID_PARAMETER) ||
      (Gop->SetMode (Gop, Gop->Mode->MaxMode) != EFI_UNSUPPORTED) || (Gop->Mode->Mode != Number)) {
    return EFI_DEVICE_ERROR;
  }
  CHAR8 Line[110];
  UINTN Length = AsciiSPrint (Line, sizeof (Line), "GOPTEST mode %u %ux%u pitch %u edge pixel OK\r\n",
                              Number, Width, Height, Pitch * 4);
  SerialPortWrite ((UINT8 *)Line, Length);
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI UefiMain (IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_HANDLE *Handles;
  UINTN Count;
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop = NULL;
  EFI_STATUS Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiGraphicsOutputProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  for (UINTN N = 0; N < Count; ++N) {
    EFI_PCI_IO_PROTOCOL *Pci;
    UINTN Seg, Bus, Dev, Func;
    if (!EFI_ERROR (gBS->HandleProtocol (Handles[N], &gEfiPciIoProtocolGuid, (VOID **)&Pci)) &&
        !EFI_ERROR (Pci->GetLocation (Pci, &Seg, &Bus, &Dev, &Func)) &&
        (Seg == 0) && (Bus == 0) && (Dev == 6) && (Func == 0)) {
      Status = gBS->HandleProtocol (Handles[N], &gEfiGraphicsOutputProtocolGuid, (VOID **)&Gop);
      break;
    }
  }
  FreePool (Handles);
  if (EFI_ERROR (Status) || (Gop == NULL)) {
    return EFI_NOT_FOUND;
  }
  UINT32 Initial = Gop->Mode->Mode;
  for (UINT32 N = 0; N < Gop->Mode->MaxMode; ++N) {
    Status = CheckMode (Gop, N);
    if (EFI_ERROR (Status)) {
      break;
    }
  }
  EFI_STATUS Restore = Gop->SetMode (Gop, Initial);
  if (EFI_ERROR (Restore)) {
    Status = Restore;
  }
  CHAR8 Line[100];
  MODERN_UI_HARDWARE_HEALTH_SUMMARY Health;
  EFI_STATUS SensorStatus = ModernUiHardwareHealthDataGetSummary (&Health);
  UINTN Length;
  if (!EFI_ERROR (SensorStatus) && !Health.DemoData && (Health.SensorCount == 1)) {
    Length = AsciiSPrint (Line, sizeof (Line), "GOPTEST thermal %d C\r\n", (INT32)Health.Sensors[0].CurrentValue);
  } else if ((SensorStatus == EFI_NOT_READY) && (Health.SensorCount == 0)) {
    Length = AsciiSPrint (Line, sizeof (Line), "GOPTEST thermal unavailable\r\n");
  } else {
    Length = AsciiSPrint (Line, sizeof (Line), "GOPTEST thermal provider error %r\r\n", SensorStatus);
    Status = EFI_DEVICE_ERROR;
  }
  SerialPortWrite ((UINT8 *)Line, Length);
  Length = AsciiSPrint (Line, sizeof (Line), "GOPTEST %a modes=%u restored=%ux%u %r\r\n",
                     EFI_ERROR (Status) ? "FAIL" : "PASS", Gop->Mode->MaxMode,
                     Gop->Mode->Info->HorizontalResolution, Gop->Mode->Info->VerticalResolution, Status);
  SerialPortWrite ((UINT8 *)Line, Length);
  return Status;
}
