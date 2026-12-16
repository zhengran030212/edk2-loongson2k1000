// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host regression with actual board DTB, libfdt and simulated PCI config space.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#undef NULL
#include "OsHandoff.c"

// Do not include libfdt.h next to edk2 FdtLib.h. They share constants.
extern int fdt_check_header(const void *);
extern int fdt_open_into(const void *, void *, int);
extern int fdt_path_offset(const void *, const char *);
extern const void *fdt_getprop(const void *, int, const char *, int *);
extern int fdt_delprop(void *, int, const char *);
extern int fdt_setprop(void *, int, const char *, const void *, int);

static UINT64 Input[8192], Tree[8192], Expected[8192];
static int Missing;
EFI_GUID gFdtTableGuid;
EFI_STATUS EFIAPI EfiGetSystemConfigurationTable(EFI_GUID *guid, VOID **ptr) {
  assert(guid == &gFdtTableGuid);
  *ptr = Missing ? NULL : Tree;
  return Missing ? EFI_NOT_FOUND : EFI_SUCCESS;
}
INTN EFIAPI CompareMem(const VOID *a, const VOID *b, UINTN l) { return memcmp(a, b, l); }
INT32 EFIAPI FdtCheckHeader(const VOID *p) { return fdt_check_header(p); }
INT32 EFIAPI FdtPathOffset(const VOID *p, const CHAR8 *s) { return fdt_path_offset(p, s); }
const VOID *EFIAPI FdtGetProp(const VOID *p, INT32 i, const CHAR8 *s, INT32 *n) {
  return fdt_getprop(p, i, s, n);
}
INT32 FdtDelProp(VOID *p, INT32 i, const CHAR8 *s) { return fdt_delprop(p, i, s); }

static const UINTN Bdf[] = {
  PCI_LIB_ADDRESS(0,4,1,0), PCI_LIB_ADDRESS(0,4,2,0), PCI_LIB_ADDRESS(0,8,0,0)
};
static const UINT32 Id[] = { 0x7a140014, 0x7a240014, 0x7a080014 };
static const UINT8 Pin[] = { 2, 3, 1 };
static UINT8 State[3], WrongId, Existing;
static unsigned Writes;

static unsigned index_at(UINTN address) {
  for (unsigned i = 0; i < 3; i++) if (address == Bdf[i]) return i;
  assert(0 && "unexpected BDF or access outside the pin byte");
  return 0;
}
UINT32 EFIAPI PciRead32(UINTN a) {
  unsigned i = index_at(a);
  return WrongId & (1U << i) ? 0xffffffffU : Id[i];
}
UINT8 EFIAPI PciRead8(UINTN a) {
  unsigned i = index_at(a - 0x3d);
  assert(!(WrongId & (1U << i)));
  return State[i];
}
UINT8 EFIAPI PciWrite8(UINTN a, UINT8 v) {
  unsigned i = index_at(a - 0x3d);
  assert(!State[i] && !(WrongId & (1U << i)) && v == Pin[i]);
  Writes++;
  return State[i] = v;
}
static void check_pins(void) {
  for (WrongId = 0; WrongId != 8; WrongId++) {
    for (Existing = 0; Existing != 8; Existing++) {
      Writes = 0;
      unsigned expected = 0;
      for (unsigned i = 0; i < 3; i++) {
        State[i] = (Existing & (1U << i)) ? 4 : 0;
        if (!((WrongId | Existing) & (1U << i))) expected++;
      }
      PlatformSetIntegratedInterruptPins();
      PlatformSetIntegratedInterruptPins();
      assert(Writes == expected);
      for (unsigned i = 0; i < 3; i++)
        assert(State[i] == ((Existing >> i & 1) ? 4 : ((WrongId >> i & 1) ? 0 : Pin[i])));
    }
  }
  puts("PASS 64 identity/pin combinations, exact byte addressing and repeat calls");
}
int main(int argc, char **argv) {
  assert(argc == 2);
  FILE *f = fopen(argv[1], "rb");
  assert(f && fread(Input, 1, sizeof Input, f) < sizeof Input && feof(f));
  fclose(f);
  assert(!fdt_check_header(Input) && !fdt_open_into(Input, Tree, sizeof Tree));
  int chosen = fdt_path_offset(Tree, "/chosen");
  assert(chosen >= 0 && fdt_getprop(Tree, chosen, "stdout-path", NULL));
  memcpy(Expected, Tree, sizeof Tree);
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION info = { .PixelFormat = PixelBlueGreenRedReserved8BitPerColor };
  EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE mode = {
    .Mode = 0, .MaxMode = 1, .Info = &info, .FrameBufferBase = 0xb8f0000, .FrameBufferSize = 8294400
  };
  EFI_GRAPHICS_OUTPUT_PROTOCOL gop = { .Mode = &mode };
  PlatformPreferLocalOsConsole(NULL);
  Missing = 1;
  PlatformPreferLocalOsConsole(&gop);
  Missing = 0;
  mode.Mode = 1;
  PlatformPreferLocalOsConsole(&gop);
  mode.Mode = 0;
  info.PixelFormat = PixelBltOnly;
  PlatformPreferLocalOsConsole(&gop);
  info.PixelFormat = PixelBlueGreenRedReserved8BitPerColor;
  mode.FrameBufferBase = 0;
  PlatformPreferLocalOsConsole(&gop);
  mode.FrameBufferBase = 0xb8f0000;
  assert(!memcmp(Tree, Expected, sizeof Tree));
  assert(!fdt_delprop(Expected, chosen, "stdout-path"));
  PlatformPreferLocalOsConsole(&gop);
  PlatformPreferLocalOsConsole(&gop);
  assert(!memcmp(Tree, Expected, sizeof Tree) && !fdt_check_header(Tree));
  assert(!fdt_getprop(Tree, chosen, "stdout-path", NULL));
  assert(!fdt_setprop(Tree, chosen, "stdout-path", "serial0", sizeof("serial0")));
  memcpy(Expected, Tree, sizeof Tree);
  PlatformPreferLocalOsConsole(&gop);
  assert(!memcmp(Tree, Expected, sizeof Tree));
  puts("PASS board DTB, physical GOP, missing GOP, invalid mode, serial override and repeat calls");
  check_pins();
  return 0;
}
