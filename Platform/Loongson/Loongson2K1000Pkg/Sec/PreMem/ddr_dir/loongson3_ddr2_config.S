/**********************************
    loongson3_ddr2_config.S
        used to set up ddr controllers MC0 and MC1
        and set up the memory space on L2 Xbar
    input: $s1--MC1 & MC0 DIMM info and Node ID
    note: $s1 is damaged by the end of this file
    original: whd
    rewrite by Chen Xinke on 11/11/2010
    1: reorder the program
    2: DIMM info and memory size is set according to $s1[MC1&0_MEMSIZE]
    note: config L2 Xbar still need to be finished,currently only support limited MEMSIZE.
    $a5.0    raw
    $a5.2    add support for 4G memsize per MC, modify the L2-Xbar config manner of MC1
            to reduce code size.
    $a5.4    Modify L2 Xbar config reg code at Interleave mode to reduce code size
            new code:
            1. according to Memsize config open space
            2. config interleave bits
    $a5.6    Modify L2 Xbar address window configuration to new pmon-kernel interface.
            (default use NO_INTERLEAVE)
    $a5.8    Modify supported Interleave bit. Add Interleave support when each MC uses 1GB or 2GB.
    v2.0    Add support for 8GB per MC.
************************************/

#######################################################
/**************************
0. $s1 reset code
**************************/
//set use which MC: 01-MC0; 10-MC1; 00-MC0&MC1
#ifdef DEBUG_DDR_PARAM
    MM_PRINTSTR("Please input DDR SELLECT :\r\n[ 8]:MC1_ONLY\r\n[ 4]:MC0_ONLY\r\n");
    li.d     $t6, 0x00
    bl     inputaddress    #input value stored in $a4
    nop
    li.d     $t6, 0xc
    and     $a4, $a4, $t6
    li.d     $t6, 0xc
    nor     $t6, $t6, $zero
    and     $s1, $s1, $t6
    or      $s1, $s1, $a4
#endif

#ifdef  AUTO_ARB_LEVEL
//store memory system info into $s3(dimm i2c addr)
#ifdef  CHECK_ARB_LEVEL_DIMM
    //store dimm i2c addr info to $s3
    srli.d    $a2, $s1, 16
    li.d     $a1, 0xffff
    and     $a2, $a2, $a1
    GET_NODE_ID_a1
    slli.d    $a1, $a1, 4
    slli.d    $a2, $a2, $a1
    or      $s3, $s3, $a2
#endif

#ifdef  DEBUG_AUTO_ARB_LEVEL
    MM_PRINTSTR("\r\ns3 = 0x");
    srli.d    $a0, $s3, 32
    bl     mm_hexserial
    nop
    MM_PRINTSTR("__")
    or    $a0, $s3, $zero
    bl     mm_hexserial
    nop
    MM_PRINTSTR("\r\n")
#endif
#endif

#ifdef  AUTO_DDR_CONFIG
    bl     PROBE_NODE_DIMM
    nop
#endif

#ifdef  PRINT_MSG
    /* show value of $s1 */
    MM_PRINTSTR("\r\n\r\ns1 = 0x");
    srli.d    $a0, $s1, 32
    bl     mm_hexserial
    nop
    MM_PRINTSTR("__")
    or    $a0, $s1, $zero
    bl     mm_hexserial
    nop
    MM_PRINTSTR("\r\n")
#endif

#ifdef LSMCD3_2
//for DDR3 RDIMM, if it has 2 rank, use only 1. temp code for 3A MC
    //check MC1 first
    srli.d    $t1, $s1, 32
    li.d     $a1, 0xd0000000
    and     $a1, $t1, $a1
    li.d     $a0, 0xd0000000
    bne     $a1, $a0, 1f      //not DDR3 RDIMM, do nothing
    nop
    li.d     $t2, 0xff00
    and     $t2, $t1, $t2      //$t2 store memsize

    li.d     $a1, 0x30000     //check slot 0 CS_MAP
    and     $a1, $t1, $a1
    li.d     $a0, 0x30000
    bne     $a1, $a0, 2f      //not 2 rank
    nop
    //slot 0 has 2 rank DIMM
    li.d     $a1, 0xfffdffff
    and     $t1, $t1, $a1      //clear cs 1
    srli.d    $t2, $t2, 1       //half memsize
2:
    li.d     $a1, 0xc0000     //check slot 1 CS_MAP
    and     $a1, $t1, $a1
    li.d     $a0, 0xc0000
    bne     $a1, $a0, 2f      //not 2 rank
    nop
    //slot 1 has 2 rank DIMM
    li.d     $a1, 0xfff7ffff
    and     $t1, $t1, $a1      //clear cs 3
    srli.d    $t2, $t2, 1       //half memsize
2:
    //use reduced(if needed) memsize
    li.d     $a1, 0xffff00ff
    and     $t1, $t1, $a1
    or      $t1, $t1, $t2
    //use modified infor for MC1
    li.d     $a1, 0xffffffff
    and     $s1, $s1, $a1
    slli.d    $t1, $t1, 32
    or      $s1, $s1, $t1
1:
    //check MC0
    li.d     $a1, 0xffffffff
    and     $t1, $s1, $a1
    li.d     $a1, 0xd0000000
    and     $a1, $t1, $a1
    li.d     $a0, 0xd0000000
    bne     $a1, $a0, 1f      //not DDR3 RDIMM, do nothing
    nop
    li.d     $t2, 0xff00
    and     $t2, $t1, $t2      //$t2 store memsize

    li.d     $a1, 0x30000     //check slot 0 CS_MAP
    and     $a1, $t1, $a1
    li.d     $a0, 0x30000
    bne     $a1, $a0, 2f      //not 2 rank
    nop
    //slot 0 has 2 rank DIMM
    li.d     $a1, 0xfffdffff
    and     $t1, $t1, $a1      //clear cs 1
    srli.d    $t2, $t2, 1       //half memsize
2:
    li.d     $a1, 0xc0000     //check slot 1 CS_MAP
    and     $a1, $t1, $a1
    li.d     $a0, 0xc0000
    bne     $a1, $a0, 2f      //not 2 rank
    nop
    //slot 1 has 2 rank DIMM
    li.d     $a1, 0xfff7ffff
    and     $t1, $t1, $a1      //clear cs 3
    srli.d    $t2, $t2, 1       //half memsize
2:
    //use reduced(if needed) memsize
    li.d     $a1, 0xffff00ff
    and     $t1, $t1, $a1
    or      $t1, $t1, $t2
    //use modified infor for MC0
    li.d     $a1, 0xffffffff00000000
    and     $s1, $s1, $a1
    or      $s1, $s1, $t1
1:
#if 1
    /* show value of $s1 */
    MM_PRINTSTR("\r\nnew $s1 = 0x");
    srli.d    $a0, $s1, 32
    bl     mm_hexserial
    nop
    MM_PRINTSTR("__")
    or    $a0, $s1, $zero
    bl     mm_hexserial
    nop
    MM_PRINTSTR("\r\n")
#endif
#endif

#ifndef LSMCD3_2
#ifdef DISABLE_DDR_A15
//hot fix for lack of address pin A15 when use LSMC. For example RS780E R1.03
    //check MC1 first
    or    $t1, $s1, $zero  //store $s1
    srli.d    $s1, $s1, 32
    GET_SDRAM_TYPE
    beqz    $a1, 1f
    nop
    GET_ROW_SIZE
    bnez    $a1, 1f  //row size diff not 0, do nothing
    nop
    //set row_size diff to 1
    li.d     $a1, 1
    slli.d    $a1, $a1, ROW_SIZE_OFFSET
    or      $s1, $s1, $a1
    //half memsize
    li.d     $t2, 0xff00
    and     $t2, $s1, $t2      //$t2 store memsize
    srli.d    $t2, $t2, 1
    li.d     $a1, 0xffff00ff
    and     $s1, $s1, $a1
    or      $s1, $s1, $t2
1:
    //reconstruct $s1
    li.d     $a1, 0xffffffff
    and     $t1, $t1, $a1
    slli.d    $s1, $s1, 32
    or      $s1, $s1, $t1

    //check MC0
    or    $t1, $s1, $zero
    slli.d    $s1, $s1, 32
    srli.d    $s1, $s1, 32
    GET_SDRAM_TYPE
    beqz    $a1, 1f
    nop
    GET_ROW_SIZE
    bnez    $a1, 1f  //row size diff not 0, do nothing
    nop
    //set row_size diff to 1
    li.d     $a1, 1
    slli.d    $a1, $a1, ROW_SIZE_OFFSET
    or      $s1, $s1, $a1
    //half memsize
    li.d     $t2, 0xff00
    and     $t2, $s1, $t2      //$t2 store memsize
    srli.d    $t2, $t2, 1
    li.d     $a1, 0xffff00ff
    and     $s1, $s1, $a1
    or      $s1, $s1, $t2
1:
    //reconstruct $s1
    li.d     $a1, 0xffffffff00000000
    and     $t1, $t1, $a1
    or      $s1, $s1, $t1
#if 1
    /* show value of $s1 */
    MM_PRINTSTR("\r\nnew $s1 = 0x");
    srli.d    $a0, $s1, 32
    bl     mm_hexserial
    nop
    MM_PRINTSTR("__")
    or    $a0, $s1, $zero
    bl     mm_hexserial
    nop
    MM_PRINTSTR("\r\n")
#endif
#endif
#endif

#ifdef DEBUG_DDR_PARAM
    MM_PRINTSTR("\r\nChange $s1?:\r\n");
    li.d     $t6, 0x00
    bl     inputaddress    #input value stored in $a4
    nop
    beqz    $a4, 1f
    nop
    or    $s1, $a4, $zero
1:
#endif

//make sure $s1[3:2] is correctly set.
    GET_MC_SEL_BITS
    li.d     $a2, 3
    bne     $a1, $a2, 1f
    nop
//$s1[3:2]=0b'11, clear to 0b'00
    li.d     $a2, 0xc
    nor     $a2, $a2, $zero
    and     $s1, $s1, $a2
1:
/**************************
1. 1. check NODE memory size.
*  2. set MC0/1_ONLY if the following 2 conditions are satisfied:
*     (1). $s1[3:2]=0b'00
*     (2). MC0 or MC1 MEMSIZE > 0.
* when use AUTO_DDR_CONFIG, one MC may have no DIMM while the other has, in this case,
* the code should.d set MC0_ONLY or MC1_ONLY in $s1 automatically, because the code of
* configuring L2-Xbar will use this message.
**************************/
    GET_MC0_ONLY
    bnez    $a1, 1f
    nop
    GET_MC1_ONLY
    bnez    $a1, 2f
    nop
//$s1[3:2]=0b'00
    //check memory size in this case
    GET_MC0_MEMSIZE
    or    $t5, $a1, $zero
    GET_MC1_MEMSIZE
    add.d   $a1, $a1, $t5
    beqz    $a1, 89f
    nop
    li.d     $t5, 0x20
    beq  $a1, $t5, 99f;     bge     $a1, $t5, 89f;99:
    nop
    GET_MC0_MEMSIZE
    bnez    $a1, 3f
    nop
    //MC0_MEMSIZE=0, MC1_MEMSIZE must !=0, set MC1_ONLY
    li.d     $t5, 0x8
    or      $s1, $s1, $t5
    b       4f
    nop
3:  //MC0_MEMSIZE!=0
    GET_MC1_MEMSIZE
    bnez    $a1, 4f
    nop
    //MC1_MEMSIZE=0 set use MC0_ONLY
    li.d     $t5, 0x4
    or      $s1, $s1, $t5
    b       4f
    nop
1:  //MC0_ONLY
    GET_MC0_MEMSIZE
    b       5f
    nop
2:  //MC1_ONLY
    GET_MC1_MEMSIZE
5:
    beqz    $a1, 89f
    nop
    li.d     $t5, 0x10
    beq  $a1, $t5, 99f;     bge     $a1, $t5, 89f;99:
    nop
4:
#if 0
    MM_PRINTSTR("\r\ns1 = 0x")
    or    $a0, $s1, $zero
    bl     mm_hexserial
    nop
    MM_PRINTSTR("\r\n")
#endif
/************************
2. set up Memory Controller.
************************/
/***********************
for single chip or multi-chip:
t0: X-bar config base
t2: chip configuration register location
$t0,$t2 shouldn't be changed to the end of this file.
**********************/
    GET_NODE_ID_a0
    li.d     $t2, PHYS_TO_UNCACHED(0x1fe00000) //no use
    li.d     $t0, PHYS_TO_UNCACHED(0x1fe00000)
    or      $t2, $t2, $a0
    or      $t0, $t0, $a0

//init MC1 will damage MC0 $s1 info
//config MC0 if not define MC1_ONLY
//-------------------------------------
10:
    GET_MC1_ONLY
    bnez    $a1, 11f
    nop

    li.d     $t3, 0x0
#ifdef  AUTO_ARB_LEVEL
    bl     SET_AUTO_ARB_LEVEL_MARK
    nop
#endif

    bl     mc_init
    nop

    MM_PRINTSTR("\r\nMC0 Config DONE\r\n")
//-------------------------------------
//config MC1 if not define MC0_ONLY
11:
    GET_MC0_ONLY
    bnez    $a1, 12f
    nop

    li.d     $t3, 0x1

    //shift MC1 DIMM info to low 32bit of $s1
    srli.d    $t5, $s1, 32
    li.d     $a1, 0xffff8000
    and     $t5, $t5, $a1
    li.d     $a1, 0xffffffff8000ffff
    and     $s1, $s1, $a1
    or      $s1, $s1, $t5

#ifdef  AUTO_ARB_LEVEL
    bl     SET_AUTO_ARB_LEVEL_MARK
    nop
#endif

    bl     mc_init
    nop

    MM_TTYDBG("\r\nMC1 Config DONE\r\n")
//-------------------------------------
12:
/*
 * This board has one controller and four 512 MiB units. The 2K1000LA
 * XBAR starts at 1fe02000 (manual table 6-5), not the chip ID registers.
 * Leave boot windows 0/1, CPU_WIN2 and the low PCI window intact.
 * Match PMON mem_win_cfg's CPU_WIN3 and mirror it for uncached accesses.
 * PEI and the DTB omit the first 256 MiB alias from the high range.
 */
    GET_MC_SEL_BITS
    li.w    $t5, 1
    bne     $a1, $t5, 89f
    GET_MC0_MEMSIZE
    li.w    $t5, 4
    bne     $a1, $t5, 89f
    dbar    0
    li.d    $t0, PHYS_TO_UNCACHED(0x1fe02000)
    L2XBAR_DISABLE_WINDOW(0x18)
    L2XBAR_DISABLE_WINDOW(0x118)
    dbar    0
    move    $a0, $zero
    XBAR_CONFIG_NODE_a0(0x18, 0x80000000, 0xffffffff80000000, 0xf0)
    XBAR_CONFIG_NODE_a0(0x118, 0x80000000, 0xffffffff80000000, 0xf0)
    dbar    0
    MM_PRINTSTR("MC0 WIN3: 0x80000000 - 0xffffffff\r\n")

    GET_MC0_MEMSIZE
    move    msize, $a1
#ifdef  PRINT_MSG
    MM_PRINTSTR("\r\nmsize = 0x")
    or    $a0, msize, $zero
    bl     mm_hexserial
    nop
    MM_PRINTSTR("\r\n")
#endif
    b       88f
    nop

89:
    la.pcrel $a0, .LwrongDdrSize
    bl      stringserial
    b       PreMemHalt
.section .rodata
.LwrongDdrSize:
    .asciz "LS2K1000LA SEC: DDR geometry requires MC0, 2 GiB\r\n"
.text
88:
    dbar 0
    nop
    nop
    nop
    nop
