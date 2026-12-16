/** Host regression harness for the LS2K1000LA CpuDxe alignment callback.
    SPDX-License-Identifier: BSD-2-Clause-Patent
    See scripts/test-ale.py for the build command and optional hardware replay.
**/
#include <assert.h>
#include <stdio.h>
#include <string.h>
#undef NULL
#include "LoongsonAlignment.c"

static EFI_CPU_INTERRUPT_HANDLER Callback;
static unsigned Failed;
typedef EFI_SYSTEM_CONTEXT_LOONGARCH64 REGS;

VOID *EFIAPI CopyMem(VOID *d, CONST VOID *s, UINTN n) {
  return memmove(d, s, n);
}

EFI_STATUS RegisterCpuInterruptHandler(EFI_EXCEPTION_TYPE n, EFI_CPU_INTERRUPT_HANDLER h) {
  assert(n == 0x90000 && h != NULL && !Callback);
  Callback = h;
  return EFI_SUCCESS;
}

VOID EFIAPI DefaultExceptionHandler(EFI_EXCEPTION_TYPE e, EFI_SYSTEM_CONTEXT c) {
  (void)e;
  (void)c;
  Failed++;
}

static void replay(const char *registers, const char *path) {
  REGS r = { .ERA = 0xb4a0c84, .ESTAT = 0x90000, .R4 = 0xffffffde,
             .R12 = 0x4ff7f, .BADV = 0xffffffde, .PRMD = 4 };
  unsigned char bytes[64] = { [30] = 4, 2, 24, 0, 0, 0, 0, 0 };
  if (registers) {
    FILE *f = fopen(registers, "rb");
    assert(f && fread(&r, 1, sizeof r, f) == sizeof r);
    fclose(f);
    f = fopen(path, "rb");
    assert(f && fread(bytes, 1, sizeof bytes, f) == sizeof bytes);
    fclose(f);
  }
  assert(r.R4 == 0xffffffde && r.R12 == 0x4ff7f && r.BADI == 0);
  REGS expected = r;
  expected.ERA += 4;
  unsigned char want[64];
  memcpy(want, bytes, 64);
  memcpy(want + 30, "\x7f\xff\x04\0", 4);
  assert(EmulateAccess(&r, 0x2980008c, bytes + 30));
  assert(!memcmp(want, bytes, 64) && !memcmp(&expected, &r, sizeof r));
  printf("PASS %s GRUB st.w 0xffffffde => 7fff0400, ERA=0x%llx, surrounding bytes and all other registers unchanged\n",
         registers ? "captured" : "synthetic", (unsigned long long)r.ERA);
}

int main(int argc, char **argv) {
  assert(argc == 1 || argc == 3);
  assert(!LoongsonAlignmentInitialize(NULL, NULL) && Callback == HandleAlignment);
  replay(NULL,NULL);
  if (argc == 3) replay(argv[1],argv[2]);
  unsigned cases = 0;
  static const unsigned ops[] = {
    0x28400000,0x28800000,0x28c00000,0x2a400000,0x2a800000,0x29400000,0x29800000,0x29c00000,
    0x38040000,0x38080000,0x380c0000,0x38240000,0x38280000,0x38140000,0x38180000,0x381c0000,
    0x24000000,0x26000000,0x25000000,0x27000000
  };
  static const unsigned sizes[] = {2,4,8,2,4,2,4,8,2,4,8,2,4,2,4,8,4,8,4,8};
  for (unsigned i=0;i<20;i++) {
    unsigned n = sizes[i];
    int store = i < 16 ? i%8 >= 5 : i >= 18;
    int sign = i < 16 ? i%8 < 2 : i == 16;
    for (unsigned align=1;align<n;align++) {
      for (unsigned k=0;k<32;k++) {
        for (int direction=-1;direction<=1;direction+=2) {
          UINT64 addr = 0x92000ff8ULL + align;
          int displacement = direction * (i < 16 ? 49 : 116);
          unsigned imm = i < 8 ? ((unsigned)displacement & 4095) :
                         i < 16 ? 7 : ((unsigned)(displacement/4) & 16383);
          unsigned op = ops[i] | (imm << 10) | (4 << 5) | k;
          REGS r = { .ERA=0x90100000, .BADV=addr };
          UINT64 regs[32] = {0};
          for (unsigned j=1;j<32;j++) regs[j] = 0xfeca135700005aaeULL + j;
          regs[4] = addr - displacement;
          regs[7] = displacement;
          memcpy(&r, regs, sizeof regs);
          REGS want = r;
          want.ERA += 4;
          unsigned char bytes[16], ref[16];
          memset(bytes, direction == 1 ? 0xfa : 0x5a,sizeof bytes);
          memcpy(ref, bytes, sizeof ref);
          if (store) {
            memcpy(ref+3, regs+k, n);
          } else if (k) {
            UINT64 d = (sign && direction==1) ? ~0ULL : 0;
            memcpy(&d, ref+3, n);
            regs[k]=d;
            memcpy(&want,regs,sizeof regs);
          }
          assert(EmulateAccess(&r,op,bytes+3));
          assert(!memcmp(ref,bytes,sizeof ref) && !memcmp(&want,&r,sizeof r));
          cases++;
        }
      }
    }
  }
  printf("PASS %u scalar cases including negative offsets, aliases, R0, sign and zero extension\n",cases);
  REGS r = { .ERA=0xb4a0c84, .BADV=0xffffffde, .R4=0xffffffde };
  unsigned rejected[] = {0,0x28000000,0x29000000,0x2b000000,0x2c000000,0x38600000,
                         0x38188000,0x38000000,0x20000000,0x21000000,0x38580000};
  for (unsigned j=0;j<sizeof rejected/sizeof rejected[0];j++) {
    assert(!EmulateAccess(&r,rejected[j]|0x8c,NULL));
  }
  assert(!EmulateAccess(&r,0x2980048c,NULL));
  UINT64 bad[] = {0x10003,0x1ffffe,0x200000,0xef6fffe,0x1fe20301,0x402c8001,0x80000001,
                  0x8fffffff,0xfffffffe,0x100000001ULL,0x9000000090000001ULL,~0ULL};
  for (unsigned j=0;j<sizeof bad/sizeof bad[0];j++) {
    r.BADV = r.R4 = bad[j];
    REGS w = r;
    assert(!EmulateAccess(&r,0x2980008c,NULL) && !memcmp(&r,&w,sizeof r));
  }
  EFI_SYSTEM_CONTEXT ctx = {.SystemContextLoongArch64=&r};
  r.ESTAT = 0x90000; r.ERA=0x1fe20300;
  Callback(9,ctx);
  r.ERA=0xb4a0c84; r.PRMD=3; Callback(9,ctx);
  r.PRMD=0; Callback(8,ctx);
  r.ESTAT=0x80000; Callback(9,ctx);
  assert(Failed==4);
  puts("PASS rejected unsupported instructions, invalid contexts, MMIO, aliases, range overflow and mismatched BADV");
  return 0;
}
