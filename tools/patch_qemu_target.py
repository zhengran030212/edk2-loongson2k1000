#!/usr/bin/env python3
"""Apply the same setup components and BDS policy to the pinned virt target."""
import re
import subprocess
import sys
from pathlib import Path

BOARD = "Platform/Loongson/Loongson2K1000Pkg"
DIRECTORY = Path("OvmfPkg/LoongArchVirt")


def replace_once(text, before, after):
    if text.count(before) != 1:
        raise ValueError(f"expected one upstream anchor: {before}")
    return text.replace(before, after)


def patch(edk, extension):
    path = DIRECTORY / f"LoongArchVirtQemu.{extension}"
    # All changes are overlays on a dedicated upstream build checkout.
    text = subprocess.check_output(["git", "-C", edk, "show", f"HEAD:{path}"], text=True)
    text = replace_once(text, "MdeModulePkg/Universal/DisplayEngineDxe/DisplayEngineDxe.inf",
                        "ModernSetupPkg/Universal/ModernDisplayEngineDxe/ModernDisplayEngineDxe.inf")
    text = replace_once(text, "MdeModulePkg/Universal/SetupBrowserDxe/SetupBrowserDxe.inf",
                        "ModernSetupPkg/SetupBrowserReview/SetupBrowserDxe.inf")
    keyboard = "MdeModulePkg/Bus/Usb/UsbKbDxe/UsbKbDxe.inf"
    prefix = "  " if extension == "dsc" else "INF  "
    text = replace_once(text, keyboard, keyboard + "\n" + prefix +
                        "MdeModulePkg/Bus/Usb/UsbMouseAbsolutePointerDxe/UsbMouseAbsolutePointerDxe.inf")
    menu = prefix + "MdeModulePkg/Application/BootManagerMenuApp/BootManagerMenuApp.inf"
    if extension == "dsc":
        text = replace_once(text, "  ModernSetupPkg/Universal/ModernDisplayEngineDxe/ModernDisplayEngineDxe.inf",
                            f"!include {BOARD}/ModernSetupEngine.dsc.inc")
        text = replace_once(text, "[LibraryClasses.common]", "[LibraryClasses.common]\n" +
                            f"!include {BOARD}/ModernSetupLibraries.dsc.inc\n" +
                            "  ModernUiHardwareHealthDataLib|ModernSetupPkg/Library/ModernUiHardwareHealthDataLib/ModernUiHardwareHealthDataLib.inf\n" +
                            f"  LoongsonBootLogLib|{BOARD}/Library/LoongsonBootLogLibNull/LoongsonBootLogLibNull.inf")
        text = replace_once(text, "OvmfPkg/Library/PlatformBootManagerLibLight/PlatformBootManagerLib.inf",
                            f"{BOARD}/Library/PlatformBootManagerLib/PlatformBootManagerLib.inf")
        text, count = re.subn(r"(?ms)^  MdeModulePkg/Application/UiApp/UiApp\.inf \{.*?^  }",
                              menu + f"\n!include {BOARD}/ModernSetupComponents.dsc.inc", text)
        if count != 1:
            raise ValueError("missing upstream UiApp libraries")
        text = replace_once(text, "{ 0x21, 0xaa, 0x2c, 0x46, 0x14, 0x76, 0x03, 0x45, 0x83, 0x6e, 0x8a, 0xb6, 0xf4, 0x66, 0x23, 0x31 }",
                            "{ 0xdc, 0x5b, 0xc2, 0xee, 0xf2, 0x67, 0x95, 0x4d, 0xb1, 0xd5, 0xf8, 0x1b, 0x20, 0x39, 0xd1, 0x1d }")
        text = replace_once(text, "[PcdsFixedAtBuild]", "[PcdsFixedAtBuild]\n" + "\n".join(
            f'  gEfiMdePkgTokenSpaceGuid.PcdUefiVariableDefault{name}|"{value}"'
            for name, value in (("Lang", "zho"), ("LangCodes", "engfrazhorus"),
                                ("PlatformLang", "zh-Hans"), ("PlatformLangCodes", "en-US;fr-FR;zh-Hans;ru-RU"))))
        text = replace_once(text, "  FatPkg/EnhancedFatDxe/Fat.inf", '  FatPkg/EnhancedFatDxe/Fat.inf {\n    <PcdsFixedAtBuild>\n      # Try PlatformLang first, then the collation driver included in this FV.\n      gEfiMdePkgTokenSpaceGuid.PcdUefiVariableDefaultPlatformLang|"en-US"\n      gEfiMdePkgTokenSpaceGuid.PcdUefiVariableDefaultLang|"eng"\n  }')
        for name, value in (("VideoHorizontalResolution", 1024), ("VideoVerticalResolution", 768),
                            ("SetupVideoHorizontalResolution", 1024), ("SetupVideoVerticalResolution", 768)):
            text, count = re.subn(rf"(\.Pcd{name}\s*\|)\s*\d+", rf"\g<1> {value}", text)
            if count != 1:
                raise ValueError(f"missing resolution PCD: {name}")
        text = replace_once(text, "[PcdsDynamicDefault]", "[PcdsDynamicDefault]\n" + "\n".join(
            f"  gEfiMdeModulePkgTokenSpaceGuid.Pcd{name}|0"
            for name in ("ConOutColumn", "ConOutRow", "SetupConOutColumn", "SetupConOutRow")))
    else:
        text = replace_once(text, "INF  MdeModulePkg/Application/UiApp/UiApp.inf",
                            menu + f"\n!include {BOARD}/ModernSetupFiles.fdf.inc")
        text += f"\n!include {BOARD}/ModernSetupRule.fdf.inc\n"
    if (edk / path).read_text() != text:
        (edk / path).write_text(text)


if __name__ == "__main__":
    for suffix in ("dsc", "fdf"):
        patch(Path(sys.argv[1]), suffix)
