#include "PmonDefs.h"
	.text
ASM_GLOBAL ASM_PFX(DdrEntryAsm)
ASM_PFX(DdrEntryAsm):
	/* SAVE0 belongs to the BSP until SEC enters C. Neither PLL nor DDR calls the other. */
	csrwr	$ra, 0x30
/*
 * Copyright (c) 2021 Loongson Technology Corporation Limited (www.loongson.cn)
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. All advertising materials mentioning features or use of this software
 *    must display the following acknowledgement:
 *  This product includes software developed by Opsycon AB, Sweden.
 * 4. The name of the author may not be used to endorse or promote products
 *    derived from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS
 * OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 * WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY
 * DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 * NOTE: All ddr code is based on the mips-ls2k. We translate mips to loongarch
 *       with the following changes:
 *           1. Replace `v0/v1/t9` with `$a4/$a5/$a6`.
 *           2. Use `$tp` to store a temporary value as 'at'.
 *           3. Temporary use of MM_PRINTSTR to avoid damaging A4, A5,
 *               mm_hexserial[64], and so on.
 *           4. Deleted some temporarily unnecessary files.
 */

#include "ddr_dir/ddr_entry.h"

    MM_PRINTSTR("\r\nStart Init Memory, wait a while......\r\n")
####################################
    or    msize, $zero, $zero
    or    $s3, $zero, $zero
//!!!!important--$s1 must be correctly set

    MM_PRINTSTR("NODE 0 MEMORY CONFIG BEGIN\r\n")
#ifdef  AUTO_DDR_CONFIG
    li.d     $s1, 0xff100004  //set use MC1 or MC0 or MC1/0 and give All device id
#else
	//li.d     $s1, 0xc2e30400c2e30404
	#ifdef DDR_S1
	li.d     $s1, DDR_S1
	#else
	li.d     $s1, 0xf0a31004
	#endif
#endif
#include "ddr_dir/loongson3_ddr2_config.S"

//close default internal mapping in ddr controller
	li.d      $t0, PHYS_TO_UNCACHED(0x1fe00424)
	ld.b      $a0, $t0, 0x1
	andi     $a0, $a0, 0xfd
	st.b      $a0, $t0, 0x1
	dbar 0

	li.d      $t0, PHYS_TO_UNCACHED(0x1fe00420)
	ld.d      $a0, $t0, 0x0
	or    $t6, $a0, $zero
	srli.d    $a0, $t6, 32
	bl     mm_hexserial
	nop
	or    $a0, $t6, $zero
	bl     mm_hexserial
	nop
	MM_PRINTSTR("\r\n")

/* Cold boot, before the first stack or DMA user. Store a distinct tag at
 * each uncached address before reading any of them. A shorted address bit
 * must not be hidden by a write/read of one word at a time or by L2.
 * Repeat with inverted data so every DQ line is exercised in both states. */
    li.d    $t0, PHYS_TO_UNCACHED(0)
    li.d    $t1, 0x55aa33cc55aa33cc
    li.w    $t2, 2
    la.pcrel $t3, .LprobeEnd
.LprobePass:
    la.pcrel $t4, .LprobeAddresses
.LprobeWrite:
    ld.wu   $t5, $t4, 0
    xor     $t6, $t5, $t1
    or      $t5, $t5, $t0
    st.d    $t6, $t5, 0
    addi.d  $t4, $t4, 4
    bltu    $t4, $t3, .LprobeWrite
    dbar    0
    la.pcrel $t4, .LprobeAddresses
DdrProbeRead:
    ld.wu   $t5, $t4, 0
    xor     $t6, $t5, $t1
    or      $t5, $t5, $t0
    ld.d    $t7, $t5, 0
    bne     $t7, $t6, DdrProbeFailed
    addi.d  $t4, $t4, 4
    bltu    $t4, $t3, DdrProbeRead
    nor     $t1, $t1, $zero
    addi.w  $t2, $t2, -1
    bnez    $t2, .LprobePass
    dbar    0
    la.pcrel $a0, .LprobePassed
    bl      stringserial
    b       .LprobeDone
DdrProbeFailed:
    li.w    $s6, 0xDA
    move    $s7, $ra
    move    $s0, $t5
    move    $s1, $t6
    move    $s2, $t7
    move    $s3, $t8
    bl      DiagRecord
    la.pcrel $a0, .LprobeAddress
    bl      stringserial
    move    $a0, $t5
    bl      hexserial
    la.pcrel $a0, .LprobeExpected
    bl      stringserial
    move    $a0, $t6
    bl      hexserial64
    la.pcrel $a0, .LprobeActual
    bl      stringserial
    move    $a0, $t7
    bl      hexserial64
    la.pcrel $a0, .LddrNewline
    bl      stringserial
    b       PreMemHalt
.section .rodata
.balign 4
.LprobeAddresses:
    .long 0x00030000
    // Toggle bits 3..27 in low memory. Bits 28..30 use the high window.
    .set probe_bit, 3
    .rept 25
    .long 0x00030000 ^ (1 << probe_bit)
    .set probe_bit, probe_bit + 1
    .endr
    .long 0x90030000, 0xa0030000, 0xc0030000
    .long 0x90000000, 0xfffffff8
.LprobeEnd:
.LprobePassed:
    .asciz "LS2K1000LA SEC: DDR low/high readback OK\r\n"
.LprobeAddress:
    .asciz "LS2K1000LA SEC: DDR readback failed @ "
.LprobeExpected:
    .asciz " expected "
.LprobeActual:
    .asciz " got "
.text
.LprobeDone:
#ifdef  DEBUG_DDR
	MM_PRINTSTR("\r\nDo test?(0xf: skip): ")
	bl     inputaddress
	nop
	andi     $a4, $a4, 0xf
	li.d     $a1, 0x1
	bgt     $a4, $a1, back_start
	nop
	li.d     $s1, 0x0010000080000000
	MM_PRINTSTR("\r\ndefault $s1 = 0x");
	srli.d    $a0, $s1, 32
	bl     mm_hexserial
	nop
	MM_PRINTSTR("__")
	or    $a0, $s1, $zero
	bl     mm_hexserial
	nop
	MM_PRINTSTR("\r\nChange test param $s1(0: skip)?: ")
	bl     inputaddress
	nop
	beqz    $a4, 1f
	nop
	or    $s1, $a4, $zero
1:
	li.d     $t1, 0x0010
	bl     test_mem
	nop
	or    $t1, $a4, $zero
	MM_PRINTSTR("\r\n")
	srli.d    $a0, $t1, 32
	bl     mm_hexserial
	nop
	or    $a0, $t1, $zero
	bl     mm_hexserial
	nop
	beqz    $t1, back_start
	nop
	MM_PRINTSTR("  Error found!!\r\n")

//2:
#endif
    b   back_start
#ifdef  AUTO_ARB_LEVEL
#include "ddr_dir/store_auto_arb_level_info.S"
#endif

#include "ddr_dir/memdebug.S"

#include "i2c.S"


#######################################
#ifdef  AUTO_DDR_CONFIG
#include "ddr_dir/detect_node_dimm_all.S"
#endif

#######################################
#include "ddr_dir/ls3A8_ddr_config.S"
#ifdef DDR3_DIMM
#include "ddr_dir/loongson3C_ddr3_leveling.S"
#endif
#ifdef ARB_LEVEL
#include "ddr_dir/ARB_level_new.S"
#endif
#ifdef  DEBUG_DDR
#include "ddr_dir/Test_Mem.S"
#endif
back_start:
	/* msize in s2 is the configured size in 512 MiB units. */
	csrrd	$ra, 0x30
	jr	$ra
