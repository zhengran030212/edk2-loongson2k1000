# Keep the existing EFI Firmware Setup device path and its saved F3 key option.
[Rule.Common.UEFI_APPLICATION.EDUCATION_SETUP]
  FILE APPLICATION = 9C4E2A17-5B3D-4E86-A2F1-7D05C3B89E42 {
    PE32 PE32 $(INF_OUTPUT)/$(MODULE_NAME).efi
    UI STRING="$(MODULE_NAME)" Optional
  }
