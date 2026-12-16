/** @file
  Education Pi console and integrated peripheral handoff.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#pragma once

#include <Protocol/GraphicsOutput.h>

VOID
PlatformSetIntegratedInterruptPins (
  VOID
  );

VOID
PlatformPreferLocalOsConsole (
  IN CONST EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop
  );
