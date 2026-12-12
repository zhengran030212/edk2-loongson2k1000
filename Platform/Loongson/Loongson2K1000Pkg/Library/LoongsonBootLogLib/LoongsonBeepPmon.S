/** @file
  Stackless GPIO39 tones for the LS2K1000LA education board.

  The two PAI_UDB_V1_5 PMON images use 128 full low/high cycles and an
  8192-iteration delay per half cycle at reset. Keep that cadence before
  the UART and PLLs. For later calls use StableCounter, including in DXE
  where a fixed instruction count can be far too short.

  Only caller-saved GPRs are used. No RAM, calls, or CSR scratch slots.
  At exit the output is low. Leave the entire group alone in SDIO mode.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#define SHORT_HALVES  256
#define LONG_HALVES   768
#define HALF_HZ       4000       /* 2 kHz square wave */
#define GAP_HALVES    512        /* 128 ms of additional silence */
#define LEAD_HALVES   1024       /* separate an error from reset */

.text
.globl LoongsonBeepReset
.globl LoongsonBeepRaw
.globl LoongsonBeepLongRaw

LoongsonBeepReset:
	li.w	$a0, 1
	li.w	$a1, SHORT_HALVES
	b	.Lcounted

LoongsonBeepLongRaw:
	li.w	$a0, 1
	li.w	$a1, LONG_HALVES
	b	.Ltimer

LoongsonBeepRaw:
	/* Accept only 1..9 short tones. In particular 0 must not wrap. */
	addi.d	$t0, $a0, -1
	sltui	$t0, $t0, 9
	beqz	$t0, .Ldone
	li.w	$a1, SHORT_HALVES
.Ltimer:
	/* CPUCFG.2.LLFTP, then CC_FREQ * CC_MUL / CC_DIV. */
	li.w	$t0, 2
	cpucfg	$t0, $t0
	bstrpick.w $t0, $t0, 14, 14
	beqz	$t0, .Lcounted
	li.w	$t0, 4
	cpucfg	$t0, $t0
	bstrpick.d $t0, $t0, 31, 0
	li.w	$t1, 5
	cpucfg	$t1, $t1
	bstrpick.d $t2, $t1, 31, 16
	beqz	$t2, .Lcounted
	bstrpick.d $t1, $t1, 15, 0
	mul.d	$t0, $t0, $t1
	div.du	$t0, $t0, $t2
	li.w	$t1, HALF_HZ
	div.du	$a2, $t0, $t1
	/* Reject missing or implausible clocks outside 1 MHz..1 GHz. */
	li.w	$t0, 250
	bltu	$a2, $t0, .Lcounted
	li.w	$t0, 250000
	bgeu	$t0, $a2, .Lgpio
.Lcounted:
	move	$a2, $zero
.Lgpio:
	li.d	$t1, 0x800000001fe00500
	csrrd	$t0, 0			/* DA=1 on the stack-failure path */
	andi	$t0, $t0, 8
	beqz	$t0, .Lmux
	bstrpick.d $t1, $t1, 47, 0
.Lmux:
	ld.w	$t0, $t1, -224		/* GENCFG0[20] selects SDIO_DATA3 */
	bstrpick.w $t0, $t0, 20, 20
	bnez	$t0, .Ldone

	/* Clear the latch before enabling the output. GPIO39 is bit 7
	 * in the high word of GPIO0_O (0x514) and GPIO0_OEN (0x504). */
	ld.w	$t0, $t1, 20
	bstrins.w $t0, $zero, 7, 7
	st.w	$t0, $t1, 20
	dbar	0
	ld.w	$t0, $t1, 4
	bstrins.w $t0, $zero, 7, 7
	st.w	$t0, $t1, 4
	dbar	0

	/* a0 = segments left, a1 = halves per segment, a2 = timer ticks
	 * per half (zero selects the reset loop), a3 = current hold length. */
	move	$t3, $a1
	li.w	$a3, 1
	li.w	$t0, 1
	beq	$a0, $t0, .Lhold
	li.w	$a3, (LEAD_HALVES + 1)
.Lhold:
	beqz	$a2, .Lfixed
	rdtime.d $t5, $zero
	li.w	$t4, 0x40000
.Lpoll:
	rdtime.d $t6, $zero
	sub.d	$t6, $t6, $t5		/* unsigned, including wraparound */
	bgeu	$t6, $a2, .Lelapsed
	addi.w	$t4, $t4, -1
	bnez	$t4, .Lpoll
	/* A stopped counter must never strand the pin high or stall boot. */
	move	$a2, $zero
.Lfixed:
	li.w	$t4, 0x2000
.Lspin:
	addi.w	$t4, $t4, -1
	nop
	bnez	$t4, .Lspin
.Lelapsed:
	addi.w	$a3, $a3, -1
	bnez	$a3, .Lhold
	li.w	$a3, 1
	addi.w	$t3, $t3, -1
	andi	$t0, $t3, 1
	beqz	$t0, .Llow
	ld.w	$t0, $t1, 20
	ori	$t0, $t0, 0x80
	st.w	$t0, $t1, 20
	dbar	0
	b	.Lhold
.Llow:
	ld.w	$t0, $t1, 20
	bstrins.w $t0, $zero, 7, 7
	st.w	$t0, $t1, 20
	dbar	0
	bnez	$t3, .Lhold
	addi.w	$a0, $a0, -1
	beqz	$a0, .Ldone
	move	$t3, $a1
	li.w	$a3, (GAP_HALVES + 1)
	b	.Lhold
.Ldone:
	jr	$ra
