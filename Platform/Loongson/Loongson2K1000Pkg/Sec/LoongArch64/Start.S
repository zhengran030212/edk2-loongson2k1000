#------------------------------------------------------------------------------
#
# SEC entry for Loongson 2K1000LA (education board / LS2K1000LA).
#
# Forked from OvmfPkg/LoongArchVirt/Sec/LoongArch64/Start.S (BSD-2-Patent,
# Copyright (c) 2024 Loongson Technology Corporation Limited) and adapted for
# real hardware: DRAM is not initialized at reset, so the SEC stage first
# programs the SoC, PLLs and the DDR3 memory controller using the assembly
# ported from Loongson PMON (pmon-ls2k1000la).
#
# SPDX-License-Identifier: BSD-2-Clause-Patent
#
#  @par Glossary:
#    - CSR - CPU Status Register
#------------------------------------------------------------------------------
#ifndef __ASSEMBLY__
#define __ASSEMBLY__
#endif

#include <Library/BaseMemoryLib.h>
#include <Register/LoongArch64/Csr.h>
#include <Protocol/DebugSupport.h>
#include <Library/LoongsonBootLog.h>

/*
 * Cold reset has no writable RAM. Keep the BSP in register-only code through
 * DDR training. Secondary cores only initialize their private CSRs and wait.
 */
#define CSR_CRMD   0x0
#define CSR_DMW0   0x180
#define CSR_DMW1   0x181
#define DMW_UC     0x8000000000000000
#define DMW_CC     0x9000000000000000

ASM_GLOBAL ASM_PFX(_ModuleEntryPoint)
ASM_PFX(_ModuleEntryPoint):
	bl	DisableInterrupts
	li.w	$a0, 0x1fff
	bl	DisableLocalInterrupts

	li.d	$t0, (DMW_UC | 0xf)
	csrwr	$t0, CSR_DMW0
	li.d	$t0, (DMW_CC | 0x1f)
	csrwr	$t0, CSR_DMW1
	li.w	$t0, (7 << 16)
	csrxchg	$zero, $t0, LOONGARCH_CSR_ECFG
	la.pcrel $t0, PreMemExceptionVector
	bstrpick.d $t0, $t0, 47, 0
	move	$t1, $t0
	csrwr	$t0, 0x88		/* TLB refill enters direct-address mode */
	li.d	$t0, DMW_CC
	or	$t1, $t1, $t0
	csrwr	$t1, 0xc
	bl	GetApicId
	bnez	$a0, SlaveMain

	/* Retain the high PC alias used by the pre-memory assembly. */
	la.pcrel $t0, .Lmapped
	li.d	$t1, DMW_CC
	or	$t0, $t0, $t1
	jirl	$zero, $t0, 0
.Lmapped:
	/* Direct addressing, cached instruction fetch and strongly ordered
	 * data. DA=PG=1 made CPU0 poll a cached copy of PLL_SYS_0 while
	 * the physical PLL was untouched on the Education Pi. */
	li.w	$t0, 0x28
	csrwr	$t0, CSR_CRMD
	li.w	$t0, (1 << 16)
	csrxchg	$t0, $t0, 0x200
	li.w	$t0, (1 << 9)
	csrxchg	$t0, $t0, 0x80
	li.w	$t0, (1 << 3)
	csrxchg	$zero, $t0, 0xc1

	/* Open the APB bridge, release the external watchdog, then set the
	 * pin mux before sending the first byte on UART0 and UART3. */
	li.d	$t0, (DMW_UC | 0xfe00001000)
	li.w	$t1, 0x1fe20000
	st.w	$t1, $t0, 0x10
	ld.w	$t1, $t0, 4
	ori	$t1, $t1, 2
	st.w	$t1, $t0, 4
	li.d	$t0, (DMW_UC | 0x1fe00500)
	li.w	$t1, ~8
	ld.w	$t2, $t0, 0
	and	$t2, $t2, $t1
	st.w	$t2, $t0, 0
	ld.w	$t2, $t0, 0x10
	and	$t2, $t2, $t1
	st.w	$t2, $t0, 0x10
	li.d	$t0, (DMW_UC | 0x1fe00420)
	ld.w	$t1, $t0, 0
	li.w	$t2, 0x3fd19
	or	$t1, $t1, $t2
	st.w	$t1, $t0, 0
	ld.w	$t1, $t0, 8
	li.w	$t2, 3		/* GENCFG1[3:0]: UART0 + UART3, four-wire mode */
	bstrins.w $t1, $t2, 3, 0
	st.w	$t1, $t0, 8
	dbar	0

	/* The Education Pi LA needs a low pulse on GPIO36 before the
	 * SiI9022A TPI responds on I2C1. The SoC reset alone can leave
	 * only the monitor DDC visible. GPIO36 and the GPIO39 buzzer
	 * share the SDIO mux. Leave the entire group alone in SDIO mode. */
	ld.w	$t1, $t0, 0
	bstrpick.w $t1, $t1, 20, 20
	bnez	$t1, .LstartSerial
	li.d	$t0, (DMW_UC | 0x1fe00500)
	ld.w	$t1, $t0, 0x14
	bstrins.w $t1, $zero, 4, 4	/* Preload GPIO36 low before enabling it. */
	st.w	$t1, $t0, 0x14
	dbar	0
	ld.w	$t1, $t0, 4
	bstrins.w $t1, $zero, 4, 4	/* OEN is active low. */
	st.w	$t1, $t0, 4
	dbar	0

	/* Hold reset across the existing 200 ms tone, then release to
	 * the board pull-up. Re-read OEN to preserve the buzzer state. */
	bl	LoongsonBeepReset
	li.d	$t0, (DMW_UC | 0x1fe00500)
	ld.w	$t1, $t0, 4
	ori	$t1, $t1, 0x10
	st.w	$t1, $t0, 4
	dbar	0
.LstartSerial:
	bl	initserial
	la.pcrel $a0, .LcoldBanner
	bl	stringserial

	/* PC-relative PMON strings have no link-vs-run delta in this image. */
	move	$s0, $zero
	bl	ClkSettingAsm
	bl	DdrEntryAsm

	/* PEI expects physical low addresses until it installs identity page
	 * tables. Keep instruction caching enabled for XIP and keep all data
	 * accesses strongly ordered while switching to the low PC alias. */
	dbar	0
	la.pcrel $t0, .LdramReady
	bstrpick.d $t0, $t0, 47, 0
	li.w	$t1, 0x28		/* DA=1, PG=0, DATF=CC, DATM=SUC */
	csrwr	$t1, CSR_CRMD
	jirl	$zero, $t0, 0
.LdramReady:
	li.d	$sp, FixedPcdGet64(PcdOvmfSecPeiTempRamBase) + FixedPcdGet32(PcdOvmfSecPeiTempRamSize)
	/* Verify the first stack slot in strongly ordered physical DRAM before
	 * a C prologue can use it. This address belongs to SEC on cold reset. */
	li.d	$t0, 0x55aa55aa55aa55aa
	st.d	$t0, $sp, -8
	dbar	0
	ld.d	$t1, $sp, -8
	bne	$t0, $t1, .LbadDdr
	nor	$t0, $t0, $zero
	st.d	$t0, $sp, -8
	dbar	0
	ld.d	$t1, $sp, -8
	bne	$t0, $t1, .LbadDdr
	bl	PostMemInit

	/* Load the exception vector base address */
	li.d	$s0, FixedPcdGet64(PcdLoongArchExceptionVectorBaseAddress)

	/* Construct SEC and PEI step exception environment */
	la.pcrel $a1, ExceptionEntryStart
	la.pcrel $t0, ExceptionEntryEnd
	sub.d	$a2, $t0, $a1
	li.w	$t0, (MAX_LOONGARCH_EXCEPTION +  MAX_LOONGARCH_INTERRUPT) * 512
	bgeu	$a2, $t0, DeadLoop
	move	$a0, $s0
	bl	CopyMem

	/* The vector contains a zero placeholder until its runtime address
	 * is patched. Publish the complete copy before changing EENTRY. */
	move	$a0, $s0
	bl	PatchAbsAddressInException
	dbar	0
	ibar	0

	/* Configure BSP reset ebase */
	move	$a0, $s0
	bl	SetExceptionBaseAddress

	/* Call the common SEC startup (hands off to the PEI core). */
	li.d	$a0, FixedPcdGet64(PcdOvmfFdBaseAddress)	# FW base
	move	$a1, $sp
	bl	SecCoreStartupWithStack
.LbadDdr:
	la.pcrel $a0, .LddrError
	bl	stringserial

/* This path must remain usable even if DDR never became writable. */
ASM_GLOBAL ASM_PFX(PreMemHalt)
ASM_PFX(PreMemHalt):
	li.w	$a0, 2
	bl	LoongsonBeepRaw
	b	DeadLoop
# End of _ModuleEntryPoint

#------------------------------------------------------------------------------
# Secondary core parking (from upstream OvmfPkg/LoongArchVirt Start.S).
#------------------------------------------------------------------------------
ASM_PFX(ClearMailBox):
	/* Clear mailbox */
	li.d	$t1, LOONGARCH_IOCSR_MBUF3
	iocsrwr.d $zero, $t1
	li.d	$t1, LOONGARCH_IOCSR_MBUF2
	iocsrwr.d $zero, $t1
	li.d	$t1, LOONGARCH_IOCSR_MBUF1
	iocsrwr.d $zero, $t1
	li.d	$t1, LOONGARCH_IOCSR_MBUF0
	iocsrwr.d $zero, $t1
	jirl	$zero, $ra, 0
# End of ClearMailBox

ASM_PFX(EnableIPI):
	/* Enable IPI interrupt */
	li.w	$t1, BIT12
	csrxchg	$t1, $t1, LOONGARCH_CSR_ECFG

	li.w	$t2, 0xFFFFFFFFU
	li.d	$t1, LOONGARCH_IOCSR_IPI_EN
	iocsrwr.w $t2, $t1
	jirl	$zero, $ra, 0
# End of EnableIPI

ASM_PFX(GetApicId):
	csrrd	$a0, LOONGARCH_CSR_CPUID
	andi	$a0, $a0, 0x3ff
	jirl	$zero, $ra, 0
# End of GetApicId

ASM_PFX(ApInitStack):
	li.d	$t1, SIZE_1KB
	csrrd	$t0, LOONGARCH_CSR_TMID
	mul.d	$t1, $t0, $t1
	li.d	$t2, FixedPcdGet32(PcdCpuMaxLogicalProcessorNumber)
	bgeu	$t0, $t2, DeadLoop
	li.d	$t0, FixedPcdGet64(PcdOvmfSecPeiTempRamBase) + FixedPcdGet32(PcdOvmfSecPeiTempRamSize) - SIZE_64KB
	sub.d	$sp, $t0, $t1
	jirl	$zero, $ra, 0
# End of ApInitStack

ASM_PFX(SlaveMain):
	/* Set AP exception handle */
	la.pcrel $a0, ApException
	bl	SetExceptionBaseAddress

	/* Clean up local mail box and open INT */
	bl	ClearMailBox
	bl	EnableIPI
	bl	EnableInterrupts

WaitForWake:
	/* Wait for wakeup */
	bl	CpuSleep
	b	WaitForWake
# End of SlaveMain

.align 12
ASM_PFX(ApException):
	csrrd	$t0, LOONGARCH_CSR_ESTAT
	srli.d	$t0, $t0, 12
	andi	$t0, $t0, 0x1
	beqz	$t0, DeadLoop

	li.d	$t0, LOONGARCH_IOCSR_IPI_STATUS
	iocsrrd.w $t1, $t0
	li.d	$t0, LOONGARCH_IOCSR_IPI_CLEAR
	iocsrwr.w $t1, $t0

	/* Read mail buf and jump to specified entry */
	li.d	$t1, LOONGARCH_IOCSR_MBUF0
	iocsrrd.d $t0, $t1
	beqz	$t0, OutOfException
	csrwr	$t0, LOONGARCH_CSR_ERA
	li.d	$t0, LOONGARCH_IOCSR_MBUF3
	iocsrrd.d $a1, $t0
	bl	ClearMailBox
	beqz	$a1, NoParameterCall

	//
	// If the parameters are not NULL, then calling happened in FW ENV.
	// Set the EBASE to be the same as BSP.
	//
	li.d	$a0, FixedPcdGet64(PcdLoongArchExceptionVectorBaseAddress)
	bl	SetExceptionBaseAddress

	bl	ApInitStack
	bl	GetApicId
	b	OutOfException
NoParameterCall:
	li.w	$t0, BIT2 // IE
	csrxchg	$zero, $t0, LOONGARCH_CSR_PRMD // Clean PIE

OutOfException:
	ertn
# End of ApException



#------------------------------------------------------------------------------
# Pre-DRAM exception vector, installed by the EENTRY/TLBRENTRY writes in
# _ModuleEntryPoint.  It is reached for any exception or interrupt taken before
# the EDK2 vector replaces it, and requests three short tones if GPIO39
# is accessible, even if the stack or DRAM is unavailable.
#------------------------------------------------------------------------------
	.align 12
ASM_PFX(PreMemExceptionVector):
	/*
	 * One slot per entry offset, 4 bytes each (ECFG.VS = 0): covers all
	 * exception codes 0..63 and the interrupt slots 64..79.
	 */
	.rept 80
	b	PreMemExceptionHandler
	.endr

PreMemExceptionHandler:
	/* A second fault while reporting the first must park, not recurse.
	 * Keep ERA, ESTAT, BADV and the TLB refill diagnostics untouched. */
	la.pcrel $t0, DeadLoop
	bstrpick.d $t0, $t0, 47, 0
	move	$t1, $t0
	csrwr	$t0, 0x88
	li.d	$t0, DMW_CC
	or	$t1, $t1, $t0
	csrwr	$t1, 0xc
	li.w	$a0, 3
	bl	LoongsonBeepRaw
	b	DeadLoop
# End of PreMemExceptionVector

	/* Also a valid exception entry with ECFG.VS = 0. */
	.align 12
ASM_PFX(DeadLoop):
	b	DeadLoop

.section .rodata
.LddrError:
	.asciz "LS2K1000LA SEC: DDR stack readback failed\r\n"
.LcoldBanner:
	.asciz "LS2K1000LA SEC: cold reset, before DDR\r\n"
.end
