DEFINE BLOCK_SIZE                 = 0x1000

# Legacy compact test profile keeps the compressed DXE volume in the reset window.
!ifndef QEMU_FIT
  DEFINE QEMU_FIT                  = FALSE
!endif

# Optional reduced feature set for compact images.
!ifndef BOARD_MIN
  DEFINE BOARD_MIN                 = FALSE
!endif

############################################################################
# FW total: 4MB of SPI NOR starting at the LoongArch reset vector window
DEFINE FW_BASE_ADDRESS            = 0x1c000000

# The board reset aperture ends at 1 MiB. The rest of the boot image is
# read from SPI into permanent memory by SpiFvPei. Preserve the existing
# diagnostic and nonvolatile variable sectors on firmware updates.
DEFINE DXE_STORE_OFFSET           = 0x100000
DEFINE DXE_STORE_SIZE             = 0x260000
DEFINE VAR_MIRROR_BASE            = 0x0EF70000
# Region geometry, consumed by the DSC PCDs.
#
DEFINE FLASH_VARSTORE_OFFSET      = 0x370000
DEFINE FLASH_VARSTORE_SIZE        = 0x40000
DEFINE FLASH_FTW_WORK_OFFSET      = 0x3B0000
DEFINE FLASH_FTW_WORK_SIZE        = 0x10000
DEFINE FLASH_FTW_SPARE_OFFSET     = 0x3C0000
DEFINE FLASH_FTW_SPARE_SIZE       = 0x40000
!if $(QEMU_FIT) == TRUE
  DEFINE FW_BLOCKS                = 0xF0
  DEFINE FW_SIZE                  = 0xF0000
  DEFINE FVMAIN_SIZE              = 0xF0000
!else
  DEFINE FW_BLOCKS                = 0x360
  DEFINE FW_SIZE                  = 0x360000
  DEFINE FVMAIN_SIZE              = 0x100000
!endif

#Set Memory layout (inside the 2MB firmware-reserve area of low RAM)
DEFINE SEC_PEI_TEMP_RAM_BASE      = 0x10000
DEFINE SEC_PEI_TEMP_RAM_SIZE      = 0x80000
DEFINE DEVICE_TREE_RAM_BASE       = 0x100000
