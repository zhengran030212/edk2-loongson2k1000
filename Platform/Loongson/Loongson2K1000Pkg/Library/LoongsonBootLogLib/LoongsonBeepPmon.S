/** @file
  Stackless GPIO39 tones for the LS2K1000LA education board.

  Hold each short note for 200 ms across three adjacent pitches, without
  any silence at pitch transitions. Long notes use twice the dwell time.
  Use the constant counter even before PLL setup. Fall back to the PAI
  PMON loop when the timer is missing, invalid or stalls during boot.

  Only caller-saved GPRs are used. No RAM, calls, or CSR scratch slots.
  At exit the output is low. Leave the entire group alone in SDIO mode.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

/* 128 cycles at 2 kHz, 216 at 2.7 kHz, 168 at 3 kHz. */
#define BASE_HALVES   256
#define MID_HALVES    432
#define TOP_HALVES    336
#define SHORT_HALVES  (BASE_HALVES + MID_HALVES + TOP_HALVES)
#define LONG_HALVES   (2 * SHORT_HALVES)
#define HALF_HZ       4000       /* base and silence half-period clock */
#define GAP_HALVES    768        /* 192 ms of additional silence */
#define LEAD_HALVES   1280       /* separate an error from reset by 320 ms */

.text
.globl LoongsonBeepReset
.globl LoongsonBeepRaw
.globl LoongsonBeepLongRaw
.globl LoongsonBeepProbe

/* Standalone EFI listening test. One 200 ms single-frequency reference
 * per call. Never substitute a counted loop for a calibration frequency. */
LoongsonBeepProbe:
	li.w	$t0, 1000
	bltu	$a0, $t0, .Lskip
	li.w	$t0, 4000
	bltu	$t0, $a0, .Lskip
	move	$a7, $a0
	li.w	$t0, 5
	div.du	$a1, $a7, $t0
	slli.w	$a1, $a1, 1
	li.w	$a0, 1
	b	.Ltimer

LoongsonBeepReset:
	li.w	$a0, 1
	b	.Lshort

LoongsonBeepLongRaw:
	li.w	$a0, 1
	li.w	$a1, LONG_HALVES
	b	.Lboot

LoongsonBeepRaw:
	/* Accept only 1..9 short tones. In particular 0 must not wrap. */
	addi.d	$t0, $a0, -1
	sltui	$t0, $t0, 9
	beqz	$t0, .Lskip
.Lshort:
	li.w	$a1, SHORT_HALVES
.Lboot:
	move	$a7, $zero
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
	/* Reject missing or implausible clocks outside 1 MHz..1 GHz. */
	li.w	$t1, 1000000
	bltu	$t0, $t1, .Lcounted
	li.w	$t1, 1000000000
	bltu	$t1, $t0, .Lcounted
	beqz	$a7, .Lpattern
	slli.w	$t1, $a7, 1
	add.d	$t2, $t0, $a7
	div.du	$a2, $t2, $t1
	move	$t7, $zero
	move	$t8, $zero
	b	.Lgpio
.Lpattern:
	/* Round to the nearest tick. Only change pitch at a falling edge. */
	li.w	$t1, HALF_HZ
	addi.d	$t2, $t0, 2000
	div.du	$a2, $t2, $t1
	li.w	$t1, 5400
	li.w	$t2, 2700
	add.d	$t2, $t0, $t2
	div.du	$a5, $t2, $t1
	li.w	$t1, 6000
	li.w	$t2, 3000
	add.d	$t2, $t0, $t2
	div.du	$a6, $t2, $t1
	li.w	$t0, SHORT_HALVES
	div.du	$t0, $a1, $t0
	li.w	$t7, (MID_HALVES + TOP_HALVES)
	li.w	$t8, TOP_HALVES
	mul.w	$t7, $t7, $t0
	mul.w	$t8, $t8, $t0
	b	.Lgpio
.Lcounted:
	bnez	$a7, .Lskip
	move	$a2, $zero
	li.w	$t0, SHORT_HALVES
	li.w	$t1, 256
	beq	$a1, $t0, .LfallbackLength
	li.w	$t1, 768
.LfallbackLength:
	move	$a1, $t1
.Lgpio:
	move	$a4, $a2
	li.d	$t1, 0x800000001fe00500
	csrrd	$t0, 0			/* DA=1 on the stack-failure path */
	andi	$t0, $t0, 8
	beqz	$t0, .Lmux
	bstrpick.d $t1, $t1, 47, 0
.Lmux:
	ld.w	$t0, $t1, -224		/* GENCFG0[20] selects SDIO_DATA3 */
	bstrpick.w $t0, $t0, 20, 20
	bnez	$t0, .Lskip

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
	 * per half (zero selects the reset loop), a3 = current hold length,
	 * a4..a6 = half periods, a7 = reference Hz or zero for boot. */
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
	bnez	$a7, .LcancelProbe
	move	$a2, $zero
	move	$a4, $zero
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
	beqz	$t3, .LendNote
	beqz	$a2, .Lhold
	bne	$t3, $t7, .LcheckTop
	move	$a2, $a5
	b	.Lhold
.LcheckTop:
	bne	$t3, $t8, .Lhold
	move	$a2, $a6
	b	.Lhold
.LendNote:
	addi.w	$a0, $a0, -1
	beqz	$a0, .Lsuccess
	move	$t3, $a1
	move	$a2, $a4
	li.w	$a3, (GAP_HALVES + 1)
	b	.Lhold
.LcancelProbe:
	ld.w	$t0, $t1, 20
	bstrins.w $t0, $zero, 7, 7
	st.w	$t0, $t1, 20
	dbar	0
.Lskip:
	move	$a0, $zero
	b	.Lreturn
.Lsuccess:
	li.w	$a0, 1
.Lreturn:
	jr	$ra
