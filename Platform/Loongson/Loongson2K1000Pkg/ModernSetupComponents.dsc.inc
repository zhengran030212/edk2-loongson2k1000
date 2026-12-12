# SPDX-License-Identifier: BSD-2-Clause-Patent
  ModernSetupPkg/Application/ModernSetupApp/ModernSetupApp.inf {
    <LibraryClasses>
      NULL|CryptoPkg/Library/IntrinsicLib/IntrinsicLib.inf
      NULL|ModernSetupPkg/Library/ModernBootMaintenanceLoaderLib/ModernBootMaintenanceLoaderLib.inf
    <BuildOptions>
      GCC:*_*_*_CC_FLAGS = -DMODERN_SETUP_NATIVE_FALLBACK_BOOT_MANAGER_MENU=1
  }
  ModernSetupPkg/Universal/ModernBootMaintenanceDxe/ModernBootMaintenanceDxe.inf {
    <LibraryClasses>
      NULL|MdeModulePkg/Library/BootMaintenanceManagerUiLib/BootMaintenanceManagerUiLib.inf
  }
