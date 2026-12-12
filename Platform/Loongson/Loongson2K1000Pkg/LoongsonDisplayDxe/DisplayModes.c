/** @file  Decode monitor timings and select the display PLL dividers.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Library/BaseMemoryLib.h>
#include "DisplayModes.h"

// Keep the PMON timing and polarities for an unidentified monitor.
STATIC CONST DISPLAY_TIMING mRecovery = { 64110, 1024, 1080, 1184, 1344, 768, 769, 772, 795, FALSE, FALSE };
STATIC CONST DISPLAY_TIMING mVga      = { 25175,  640,  656,  752,  800, 480, 490, 492, 525, TRUE, TRUE };
STATIC CONST DISPLAY_TIMING mSvga     = { 40000,  800,  840,  968, 1056, 600, 601, 605, 628, FALSE, FALSE };
STATIC CONST DISPLAY_TIMING mXga      = { 65000, 1024, 1048, 1184, 1344, 768, 771, 777, 806, TRUE, TRUE };

STATIC CONST struct {
  UINT8           Vic;
  DISPLAY_TIMING  Timing;
} mCtaModes[] = {
  {  4, {  74250, 1280, 1390, 1430, 1650,  720, 725, 730,  750, FALSE, FALSE } },
  { 16, { 148500, 1920, 2008, 2052, 2200, 1080, 1084, 1089, 1125, FALSE, FALSE } },
  { 19, {  74250, 1280, 1720, 1760, 1980,  720, 725, 730,  750, FALSE, FALSE } },
  { 31, { 148500, 1920, 2448, 2492, 2640, 1080, 1084, 1089, 1125, FALSE, FALSE } },
};

STATIC BOOLEAN FindPll (UINT32 Target, DISPLAY_MODE *Mode)
{
  UINT32 BestError = MAX_UINT32;

  // 100 MHz reference. PMON constrains the VCO to 1.2–3.2 GHz.
  for (UINT32 Post = 1; Post <= 63; ++Post) {
    for (UINT32 Ref = 3; Ref <= 5; ++Ref) {
      UINT32 Den = Ref * Post;
      UINT32 Loop = (Target * Den + 50000) / 100000;
      Loop = MAX (12 * Ref, MIN (Loop, 32 * Ref));
      UINT32 Clock = (100000 * Loop + Den / 2) / Den;
      UINT32 Error = (Clock < Target) ? Target - Clock : Clock - Target;
      if ((Clock >= 25000) && (Clock <= 165000) && (Error < BestError)) {
        Mode->ClockKHz = Clock;
        Mode->Loop = (UINT16)Loop;
        Mode->Ref  = (UINT16)Ref;
        Mode->Post = (UINT16)Post;
        BestError = Error;
      }
    }
  }
  return BestError <= Target / 200; // Within 0.5% of the advertised clock.
}

STATIC VOID AddMode (DISPLAY_MODES *Modes, CONST DISPLAY_TIMING *T)
{
  if ((Modes->Count == MAX_VIDEO_MODES) ||
      (T->Width < 640) || (T->Width > 1920) || (T->Height < 480) || (T->Height > 1080) ||
      (T->ClockKHz < 25000) || (T->ClockKHz > 165000) ||
      (T->Width >= T->HStart) || (T->HStart >= T->HEnd) || (T->HEnd > T->HTotal) ||
      (T->Height >= T->VStart) || (T->VStart >= T->VEnd) || (T->VEnd > T->VTotal) ||
      (T->HTotal > 0x1fff) || (T->VTotal > 0xfff)) {
    return;
  }
  UINT32 FramePixels = (UINT32)T->HTotal * T->VTotal;
  if ((T->ClockKHz * 1000 < 24 * FramePixels) || (T->ClockKHz * 1000 > 61 * FramePixels)) {
    return;
  }
  for (UINT32 N = 0; N < Modes->Count; ++N) {
    if ((Modes->Items[N].Timing.Width == T->Width) && (Modes->Items[N].Timing.Height == T->Height)) {
      return; // GOP distinguishes sizes, not refresh rates. Prefer the first descriptor.
    }
  }
  DISPLAY_MODE *Mode = &Modes->Items[Modes->Count];
  if (FindPll (T->ClockKHz, Mode)) {
    Mode->Timing = *T;
    ++Modes->Count;
  }
}

STATIC BOOLEAN ChecksumOk (CONST UINT8 *Block)
{
  UINT8 Sum = 0;
  for (UINTN I = 0; I < EDID_BLOCK_SIZE; ++I) {
    Sum = (UINT8)(Sum + Block[I]);
  }
  return Sum == 0;
}

BOOLEAN ValidEdidBase (CONST UINT8 *Block)
{
  STATIC CONST UINT8 Header[] = { 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0 };
  return (CompareMem (Block, Header, sizeof (Header)) == 0) && (Block[18] == 1) &&
         ((Block[20] & BIT7) != 0) && ChecksumOk (Block);
}

STATIC VOID AddDetailedTiming (DISPLAY_MODES *Modes, CONST UINT8 *D)
{
  DISPLAY_TIMING T;
  // Progressive digital separate sync, no stereo or border pixels.
  if (((D[17] & 0xf9) != 0x18) || (D[15] != 0) || (D[16] != 0)) {
    return;
  }
  T.ClockKHz = (D[0] | (D[1] << 8)) * 10;
  T.Width    = D[2] | ((D[4] & 0xf0) << 4);
  T.HTotal   = T.Width + (D[3] | ((D[4] & 0x0f) << 8));
  T.Height   = D[5] | ((D[7] & 0xf0) << 4);
  T.VTotal   = T.Height + (D[6] | ((D[7] & 0x0f) << 8));
  T.HStart   = T.Width + (D[8] | ((D[11] & 0xc0) << 2));
  T.HEnd     = T.HStart + (D[9] | ((D[11] & 0x30) << 4));
  T.VStart   = T.Height + ((D[10] >> 4) | ((D[11] & 0x0c) << 2));
  T.VEnd     = T.VStart + ((D[10] & 0x0f) | ((D[11] & 3) << 4));
  T.HNegative = (D[17] & BIT1) == 0;
  T.VNegative = (D[17] & BIT2) == 0;
  AddMode (Modes, &T);
}

STATIC VOID AddCtaModes (DISPLAY_MODES *Modes, CONST UINT8 *Ext)
{
  UINTN End = Ext[2];
  if ((Ext[0] != 2) || (Ext[1] < 3) || (End < 4) || (End > 127) || !ChecksumOk (Ext)) {
    return;
  }
  // Validate the complete Data Block Collection before trusting its entries.
  for (UINTN Pos = 4; Pos < End;) {
    Pos += 1 + (Ext[Pos] & 31);
    if (Pos > End) {
      return;
    }
  }
  for (UINTN Pass = 0; Pass < 2; ++Pass) {
    for (UINTN Pos = 4; Pos < End;) {
      UINT8 Tag = Ext[Pos++];
      UINTN Limit = Pos + (Tag & 31);
      if (Tag >> 5 == 2) {
        for (UINTN I = Pos; I < Limit; ++I) {
          UINT8 Vic = Ext[I] & 0x7f;
          if (((Ext[I] & BIT7) == 0) != (Pass == 1)) {
            continue;
          }
          if (Vic == 1) {
            AddMode (Modes, &mVga);
          }
          for (UINTN J = 0; J < ARRAY_SIZE (mCtaModes); ++J) {
            if (Vic == mCtaModes[J].Vic) {
              AddMode (Modes, &mCtaModes[J].Timing);
            }
          }
        }
      }
      Pos = Limit;
    }
  }
  for (UINTN Pos = End; Pos + 18 <= 127; Pos += 18) {
    AddDetailedTiming (Modes, Ext + Pos);
  }
}

VOID GetMonitorModes (DISPLAY_MODES *Modes, CONST UINT8 *Base, CONST UINT8 *Extension)
{
  Modes->Count = 0;
  for (UINTN Pos = 54; Pos < 126; Pos += 18) {
    AddDetailedTiming (Modes, Base + Pos);
  }
  if (Extension != NULL) {
    AddCtaModes (Modes, Extension);
  }
  if ((Base[36] & BIT3) != 0) {
    AddMode (Modes, &mXga);
  }
  if ((Base[35] & BIT0) != 0) {
    AddMode (Modes, &mSvga);
  }
  if ((Base[35] & BIT5) != 0) {
    AddMode (Modes, &mVga);
  }
}

VOID GetRecoveryMode (DISPLAY_MODES *Modes)
{
  Modes->Count = 0;
  AddMode (Modes, &mRecovery);
}
