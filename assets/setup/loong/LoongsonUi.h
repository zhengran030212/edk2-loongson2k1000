/** Graphical interface for the Loongson Education Pi LA. SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef LOONGSON_UI_H
#define LOONGSON_UI_H
#ifdef LA_DESKTOP
#include <stdint.h>
#include <stddef.h>
typedef uint32_t UINT32;
typedef uint16_t UINT16;
typedef uint8_t UINT8;
typedef uintptr_t UINTN;
typedef wchar_t CHAR16;
#else
#include <Uefi.h>
#endif

typedef struct {int X,Y,W,H;} LA_BOX;
typedef struct {
  UINT32 *Pixels;
  int W,H;
  int Zh, Page, Tab, Focus, Selected, Count;
  int Ready, Thermal;
  const CHAR16 *Temp, *Health, *Resolution, *Memory, *Boot, *Devices, *Firmware;
  const CHAR16 *Time;
} LA_VIEW;

int LaSupported (int Width, int Height);
LA_BOX LaCard (int Index, int Count);
LA_BOX LaTab (int Index);
LA_BOX LaArea (void);
LA_BOX LaRail (int Index);
LA_BOX LaScaled (int W, int H, LA_BOX Box);
int LaMove (int Index, int Count, int Direction);
void LaPaint (LA_VIEW *V);
void LaFinish (LA_VIEW *V);
void LaRow (LA_VIEW *V, LA_BOX Row, const CHAR16 *Title, const CHAR16 *Detail, const CHAR16 *State, int Chosen);
void LaPanel (LA_VIEW *V, LA_BOX PhysicalBox);
void LaLiveTime (LA_VIEW *V);
LA_BOX LaExitItem (int Index);
LA_BOX LaSecurityItem (void);
void LaExitPage (LA_VIEW *V, int Selected, const CHAR16 *const *Items, const CHAR16 *Language);
void LaSecurityPage (LA_VIEW *V, const CHAR16 *const *State, const CHAR16 *Entry);
void LaListHeading (LA_VIEW *V, const CHAR16 *Primary, const CHAR16 *Other);
#endif
