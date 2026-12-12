/** @file  Display timings supported by the LS2K1000LA and SiI9022A.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef LOONGSON_DISPLAY_MODES_H_
#define LOONGSON_DISPLAY_MODES_H_

#include <Uefi.h>

#define EDID_BLOCK_SIZE  128
#define MAX_VIDEO_MODES  20

typedef struct {
  UINT32   ClockKHz;
  UINT16   Width, HStart, HEnd, HTotal;
  UINT16   Height, VStart, VEnd, VTotal;
  BOOLEAN  HNegative, VNegative;
} DISPLAY_TIMING;

typedef struct {
  DISPLAY_TIMING  Timing;
  UINT32          ClockKHz; // Actual PLL output, rounded to kHz
  UINT16          Loop, Ref, Post;
} DISPLAY_MODE;

typedef struct {
  UINT32        Count;
  DISPLAY_MODE  Items[MAX_VIDEO_MODES];
} DISPLAY_MODES;

BOOLEAN ValidEdidBase (CONST UINT8 *Block);
VOID GetMonitorModes (DISPLAY_MODES *Modes, CONST UINT8 *Base, CONST UINT8 *Extension);
VOID GetRecoveryMode (DISPLAY_MODES *Modes);

#endif
