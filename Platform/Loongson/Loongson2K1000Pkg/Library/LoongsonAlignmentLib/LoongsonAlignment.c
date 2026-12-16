/** @file
  Emulate scalar integer alignment faults in third-party EFI images on LA264.
  Only linked into the Education Pi CpuDxe. CPUCFG.1.UAL is zero on this SoC.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CpuExceptionHandlerLib.h>
#include <Library/PcdLib.h>
#include <Register/LoongArch64/Csr.h>

// The default diagnostic path in the pinned LoongArch DXE exception library.
VOID
EFIAPI
DefaultExceptionHandler (
  IN     EFI_EXCEPTION_TYPE  ExceptionType,
  IN OUT EFI_SYSTEM_CONTEXT  SystemContext
  );

STATIC_ASSERT (OFFSET_OF (EFI_SYSTEM_CONTEXT_LOONGARCH64, R31) == 31 * sizeof (UINT64), "Unexpected GPR layout");

STATIC
BOOLEAN
IsSystemRam (
  IN UINT64  Address,
  IN UINTN   Width
  )
{
  // Identity-mapped DDR in PlatformPei/MemDetect.c. Leave the vector page,
  // boot scratch, variable mirror, all DMW aliases and device ranges alone.
  return ((Address >= 0x200000) &&
          (Address <= FixedPcdGet64 (PcdFlashNvStorageVariableBase64) - Width)) ||
         ((Address >= 0x90000000ULL) && (Address <= 0x100000000ULL - Width));
}

STATIC
UINT64
ReadGpr (
  IN CONST EFI_SYSTEM_CONTEXT_LOONGARCH64  *Context,
  IN UINT32                                Reg
  )
{
  UINT64  Value;

  if (Reg == 0) {
    return 0;
  }

  CopyMem (&Value, (CONST UINT8 *)Context + Reg * sizeof (Value), sizeof (Value));
  return Value;
}

/**
  Decode only integer LD/ST, LDX/STX and LDPTR/STPTR. Reconstruct the
  effective address independently before changing memory or saved state.
**/
STATIC
BOOLEAN
EmulateAccess (
  IN OUT EFI_SYSTEM_CONTEXT_LOONGARCH64  *Context,
  IN     UINT32                          Insn,
  IN OUT volatile UINT8                  *Bytes
  )
{
  UINT32  Op;
  UINT32  Rd;
  UINTN   Width;
  UINTN   Index;
  UINT64  Offset;
  UINT64  Address;
  UINT64  Value;
  UINT64  Sign;
  BOOLEAN Store;
  BOOLEAN Extend;

  Rd      = Insn & 31;
  Address = ReadGpr (Context, (Insn >> 5) & 31);
  if ((Insn & 0xfc000000U) == 0x24000000U) {
    // LDPTR.W/D, STPTR.W/D use a signed 14-bit displacement in words.
    Width  = ((Insn & BIT25) != 0) ? 8 : 4;
    Store  = (Insn & BIT24) != 0;
    Extend = Width == 4;
    Offset = ((((UINT64)(Insn >> 10) & 0x3fff) ^ 0x2000) - 0x2000) << 2;
  } else {
    if ((Insn & 0xfc000000U) == 0x28000000U) {
      Op     = (Insn >> 22) & 15;
      Offset = (((UINT64)(Insn >> 10) & 0xfff) ^ 0x800) - 0x800;
    } else if ((Insn & 0xffc38000U) == 0x38000000U) {
      // Bits 17:15 must be zero. Excludes atomics and bound checks.
      Op     = (Insn >> 18) & 15;
      Offset = ReadGpr (Context, (Insn >> 10) & 31);
    } else {
      return FALSE;
    }

    // Within each family these are H, W, D, ST.H/W/D and HU/WU.
    if (!(((Op >= 1) && (Op <= 3)) || ((Op >= 5) && (Op <= 7)) ||
          (Op == 9) || (Op == 10))) {
      return FALSE;
    }

    Width  = 1U << (Op & 3);
    Store  = (Op >= 5) && (Op <= 7);
    Extend = (Op == 1) || (Op == 2);
  }

  Address += Offset;
  if ((Context->BADV != Address) || ((Address & (Width - 1)) == 0) ||
      !IsSystemRam (Address, Width)) {
    return FALSE;
  }

  // Volatile byte operations must stay byte operations even under LTO.
  if (Store) {
    Value = ReadGpr (Context, Rd);
    for (Index = 0; Index < Width; Index++) {
      Bytes[Index] = (UINT8)(Value >> (Index * 8));
    }
  } else {
    Value = 0;
    for (Index = 0; Index < Width; Index++) {
      Value |= (UINT64)Bytes[Index] << (Index * 8);
    }

    if (Extend) {
      Sign  = 1ULL << ((Width * 8) - 1);
      Value = (Value ^ Sign) - Sign;
    }

    if (Rd != 0) {
      CopyMem ((UINT8 *)Context + Rd * sizeof (Value), &Value, sizeof (Value));
    }
  }

  Context->ERA += sizeof (Insn);
  return TRUE;
}

STATIC
VOID
EFIAPI
HandleAlignment (
  IN     EFI_EXCEPTION_TYPE  ExceptionType,
  IN OUT EFI_SYSTEM_CONTEXT  SystemContext
  )
{
  EFI_SYSTEM_CONTEXT_LOONGARCH64  *Context;
  UINT32                          Insn;

  Context = SystemContext.SystemContextLoongArch64;
  if ((ExceptionType == EXCEPT_LOONGARCH_ALE) &&
      ((Context->ESTAT & CSR_ESTAT_EXC) == (EXCEPT_LOONGARCH_ALE << CSR_ESTAT_EXC_SHIFT)) &&
      ((Context->PRMD & 3) == 0) &&
      ((Context->ERA & 3) == 0) && IsSystemRam (Context->ERA, sizeof (Insn))) {
    // The LS2K1000LA can report BADI=0 on ALE. Fetch the aligned instruction
    // at the saved ERA. The DXE exception epilogue restores both ERA and GPRs.
    Insn = *(CONST volatile UINT32 *)(UINTN)Context->ERA;
    if (EmulateAccess (Context, Insn, (volatile UINT8 *)(UINTN)Context->BADV)) {
      return;
    }
  }

  DefaultExceptionHandler (ExceptionType, SystemContext);
}

EFI_STATUS
EFIAPI
LoongsonAlignmentInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  // The LoongArch library accepts ESTAT-encoded selectors on registration
  // but delivers the decoded exception number to the callback.
  return RegisterCpuInterruptHandler (
           EXCEPT_LOONGARCH_ALE << CSR_ESTAT_EXC_SHIFT,
           HandleAlignment
           );
}
