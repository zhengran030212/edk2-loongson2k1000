# LS2K1000 OHCI companion

Based on the Intel BSD-licensed [EDK II UDK2018 OHCI driver](https://github.com/tianocore/edk2/tree/UDK2018/QuarkSocPkg/QuarkSouthCluster/Usb/Ohci/Dxe)
and its private copy of [UsbHostController.h](https://github.com/tianocore/edk2/blob/UDK2018/MdePkg/Include/Protocol/UsbHostController.h).
Original file notices retained. The EFI_USB_HC_PROTOCOL is internal only.
The current UsbBusDxe binds to the EFI_USB2_HC_PROTOCOL wrapper. OHCI handles
low/full speed devices handed off by EHCI. The PCI common buffer must be
identity mapped below 4 GiB. Isochronous transfers are not supported.
