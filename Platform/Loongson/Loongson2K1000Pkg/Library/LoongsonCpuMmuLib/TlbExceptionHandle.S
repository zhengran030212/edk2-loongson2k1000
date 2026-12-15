/* @file LS2K1000LA software TLB refill for the EDK2 4 KiB page tables.
 * The two board cores have separate save slots in the copied vector page.
 * Refill runs in direct-address mode and does not use the interrupted stack.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */
#include <Register/LoongArch64/Csr.h>

.text
.balign 64
ASM_GLOBAL ASM_PFX(HandleTlbRefillStart)
ASM_GLOBAL ASM_PFX(HandleTlbRefillEnd)
ASM_PFX(HandleTlbRefillStart):
	csrwr	$t0, LOONGARCH_CSR_TLBRSAVE
	/* Access the vector and page tables by physical address even on
	 * early cores/models which retain PG on entry to the refill vector. */
	csrrd	$t0, LOONGARCH_CSR_CRMD
	bstrins.d $t0, $zero, 4, 3
	/* SEC uses strongly ordered data for device I/O. After paging
	 * starts, the PTEs can be dirty in the write-back data cache.
	 * Read them with DATM=CC while the refill executes in DA mode. */
	bstrins.d $t0, $zero, 8, 7
	ori	$t0, $t0, 0x88
	csrwr	$t0, LOONGARCH_CSR_CRMD
	csrrd	$t0, LOONGARCH_CSR_CPUID
	andi	$t0, $t0, 1
	bnez	$t0, .Lap
	la.pcrel $t0, .LsaveBsp
	b	.Lsave
.Lap:
	la.pcrel $t0, .LsaveAp
.Lsave:
	st.d	$t1, $t0, 0
	st.d	$t2, $t0, 8
	st.d	$t3, $t0, 16
	st.d	$t4, $t0, 24

	csrrd	$t1, LOONGARCH_CSR_TLBRBADV
	csrrd	$t2, LOONGARCH_CSR_PGD
	beqz	$t2, .Linvalid
	/* CpuMmuInitLib uses 9-bit directory indices, with 3-5 levels. */
	csrrd	$t4, LOONGARCH_CSR_PWCTL1
	bstrpick.d $t3, $t4, 23, 18
	bnez	$t3, .Lfive
	bstrpick.d $t3, $t4, 11, 6
	bnez	$t3, .Lfour
	li.w	$t3, 30
	b	.Ldir
.Lfive:
	li.w	$t3, 48
	b	.Ldir
.Lfour:
	li.w	$t3, 39
.Ldir:
	srl.d	$t4, $t1, $t3
	andi	$t4, $t4, 0x1ff
	slli.d	$t4, $t4, 3
	add.d	$t4, $t4, $t2
	ld.d	$t2, $t4, 0
	beqz	$t2, .Linvalid
	andi	$t4, $t2, 0x40		/* huge directory leaf */
	bnez	$t4, .Lhuge
	addi.w	$t3, $t3, -9
	li.w	$t4, 12
	bne	$t3, $t4, .Ldir

	/* Fetch the even/odd PTE pair. Directory pointers are page aligned. */
	srli.d	$t1, $t1, 12
	andi	$t1, $t1, 0x1fe
	slli.d	$t1, $t1, 3
	add.d	$t4, $t2, $t1
	ld.d	$t1, $t4, 0
	ld.d	$t2, $t4, 8
	b	.Lfill
.Lhuge:
	/* Expand the requested pair within the huge mapping. Preserve its
	 * permission and MAT bits; huge Global is bit 12, normal Global bit 6. */
	bstrpick.d $t4, $t2, 12, 12
	bstrins.d $t2, $t4, 6, 6
	bstrins.d $t2, $zero, 12, 12
	li.w	$t4, 1
	sll.d	$t4, $t4, $t3
	addi.d	$t4, $t4, -1
	and	$t1, $t1, $t4
	bstrins.d $t1, $zero, 12, 0	/* pair base within block */
	or	$t1, $t1, $t2
	li.w	$t4, 0x1000
	add.d	$t2, $t1, $t4
	b	.Lfill
.Linvalid:
	move	$t1, $zero
	move	$t2, $zero
.Lfill:
	csrwr	$t1, LOONGARCH_CSR_TLBRELO0
	csrwr	$t2, LOONGARCH_CSR_TLBRELO1
	csrrd	$t4, LOONGARCH_CSR_TLBREHI
	li.w	$t3, 12
	bstrins.d $t4, $t3, 5, 0
	csrwr	$t4, LOONGARCH_CSR_TLBREHI
	tlbfill
	ld.d	$t1, $t0, 0
	ld.d	$t2, $t0, 8
	ld.d	$t3, $t0, 16
	ld.d	$t4, $t0, 24
	csrrd	$t0, LOONGARCH_CSR_TLBRSAVE
	ertn
.balign 64
.LsaveBsp:
	.space 64
.LsaveAp:
	.space 64
ASM_PFX(HandleTlbRefillEnd):
