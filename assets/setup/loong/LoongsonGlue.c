/** Bind the Education Pi renderer to the live setup providers.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include "ModernSetupAppInternal.h"

static LA_VIEW mView;
static CHAR16 mMemory[32], mRes[32], mBoot[40], mDevice[40], mThermal[28], mServices[48], mFirmware[48], mClock[24];

BOOLEAN
LaIsActive (MODERN_UI_RENDER_CONTEXT *Ui)
{
  CONST CHAR8 *Lang = ModernUiGetLanguage ();
  return (BOOLEAN)(Ui && Lang && (Lang[0]=='z'||Lang[0]=='e') && LaSupported ((int)Ui->Width, (int)Ui->Height));
}

STATIC
VOID
ClockString (VOID)
{
  EFI_TIME T;
  mClock[0]=0;
  if (!EFI_ERROR(gRT->GetTime (&T,NULL)) && T.Year>=1900 && T.Year<=9999 &&
      T.Month>=1 && T.Month<=12 && T.Day>=1 && T.Day<=31 &&
      T.Hour<=23 && T.Minute<=59 && T.Second<=59) {
    UnicodeSPrint(mClock,sizeof(mClock),L"%02u:%02u:%02u",T.Hour,T.Minute,T.Second);
  }
}

BOOLEAN
LaStart (MODERN_UI_RENDER_CONTEXT *Ui, SETUP_PAGE Page, SETUP_FOCUS Focus, UINTN Selection)
{
  MODERN_SETUP_PROVIDER_SNAPSHOT Data;
  MODERN_SETUP_PROVIDER_HEALTH_SUMMARY Health;
  BOOLEAN Zh;
  if (!LaIsActive(Ui))return FALSE;
  ZeroMem(&mView,sizeof(mView));
  mView.Pixels=ModernUiFramePixels(Ui);
  if(!mView.Pixels)return FALSE;
  mView.W=(int)Ui->Width;
  mView.H=(int)Ui->Height;
  Zh=(BOOLEAN)(ModernUiGetLanguage()[0]=='z');
  mView.Zh=Zh;
  mView.Page=(int)Page;
  mView.Tab=Page==PageDashboard||Page==PageSystemInfo?0:Page==PageBoot?2:Page==PageSecurity?3:Page==PageExit?4:1;
  mView.Focus=(Focus==SetupFocusContent);
  mView.Count=(int)ModernSetupDashboardVisibleQuickCardCount();
  mView.Selected=Selection<(UINTN)mView.Count?(int)Selection:0;
  ModernSetupGetCachedProviderSnapshot (&Data);
  ModernSetupGetProviderHealthSummary (&Data,&Health);
  mView.Ready=Health.State==ModernSetupProviderHealthReady;
  UnicodeSPrint(mMemory,sizeof(mMemory),L"%lu MiB",Data.Platform.MemorySizeMb);
  UnicodeSPrint(mRes,sizeof(mRes),L"%u × %u",Ui->Width,Ui->Height);
  UnicodeSPrint(mServices,sizeof(mServices),Zh?L"%u / %u  项服务就绪":L"%u / %u services ready",
    Health.ReadyProviders,Health.TotalProviders);
  if(Page==PageDashboard){
    UnicodeSPrint(mBoot,sizeof(mBoot),Zh?L"%u 个启动项":L"%u boot entries",ModernSetupGetBootCount());
    UnicodeSPrint(mDevice,sizeof(mDevice),Zh?L"%u 个设备":L"%u devices",ModernSetupGetVisibleDeviceCount());
    UnicodeSPrint(mFirmware,sizeof(mFirmware),L"%s",Data.Firmware.Vendor);
  }
  if(!EFI_ERROR(Data.HardwareHealthStatus) && Data.HardwareHealth.SensorCount>0 &&
      !Data.HardwareHealth.DemoData && StrCmp(Data.HardwareHealth.Sensors[0].Unit,L"C")==0){
    UnicodeSPrint(mThermal,sizeof(mThermal),L"%d °C",Data.HardwareHealth.Sensors[0].CurrentValue);
    mView.Thermal=1;
  }
  ClockString();
  mView.Time=mClock;
  mView.Temp=mThermal;
  mView.Health=mServices;
  mView.Memory=mMemory;
  mView.Resolution=mRes;
  mView.Boot=mBoot;
  mView.Devices=mDevice;
  mView.Firmware=mFirmware[0]?mFirmware:L"EDK II";
  LaPaint(&mView);
  return TRUE;
}

VOID
LaEnd (MODERN_UI_RENDER_CONTEXT *Ui, CONST MODERN_UI_THEME *Theme, CONST CHAR16 *Message)
{
  LaFinish(&mView);
  if(Message && Message[0]) {
    MODERN_UI_RECT R=LaPhysical(Ui,(LA_BOX){966,1005,897,62});
    ModernUiFillRect(Ui,R,Theme->SurfaceRaised);
    ModernUiDrawTextFit(Ui,R.X+16,R.Y+(R.Height-18)/2,R.Width-32,Message,Theme->Text,Theme->SurfaceRaised);
  }
}
VOID
LaAppRow (MODERN_UI_RECT Row, CONST CHAR16 *Title, CONST CHAR16 *Detail, CONST CHAR16 *State, BOOLEAN Chosen)
{
  LaRow(&mView,(LA_BOX){(int)Row.X,(int)Row.Y,(int)Row.Width,(int)Row.Height},Title,Detail,State,Chosen);
}
VOID
LaAppPanel (MODERN_UI_RECT R)
{
  LaPanel(&mView,(LA_BOX){(int)R.X,(int)R.Y,(int)R.Width,(int)R.Height});
}
MODERN_UI_RECT
LaPhysical (MODERN_UI_RENDER_CONTEXT *Ui, LA_BOX Design)
{
  LA_BOX B=LaScaled((int)Ui->Width,(int)Ui->Height,Design);
  return (MODERN_UI_RECT){(UINTN)B.X,(UINTN)B.Y,(UINTN)B.W,(UINTN)B.H};
}
BOOLEAN
LaInside (MODERN_UI_RENDER_CONTEXT *Ui, LA_BOX Box, UINTN X,UINTN Y)
{
  MODERN_UI_RECT R=LaPhysical(Ui,Box);
  return (BOOLEAN)(X>=R.X && X-R.X<R.Width && Y>=R.Y && Y-R.Y<R.Height);
}
VOID
LaRefresh (MODERN_UI_RENDER_CONTEXT *Ui)
{
  MODERN_UI_RECT Clock;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Background={0x20,0x15,0x0f,0};
  if (!mView.Pixels || mView.W!=(int)Ui->Width || mView.H!=(int)Ui->Height)return;
  if (!mClock[0])return;
  ClockString();
  Clock=LaPhysical(Ui,(LA_BOX){1692,21,168,66});
  ModernUiBeginFrame();
  mView.Pixels=ModernUiFramePixels(Ui);
  if (mView.Pixels){
    ModernUiFillRect(Ui,Clock,Background);
    LaLiveTime(&mView);
  }
  ModernUiEndRegion(Clock);
}

LA_VIEW *
LaCurrentView (VOID)
{
  return &mView;
}

UINTN
LaLanguageTop (MODERN_UI_RENDER_CONTEXT *Ui)
{
  MODERN_UI_RECT Last = LaPhysical (Ui, LaExitItem (3));
  return Last.Y + Last.Height - 14 - MODERN_SETUP_LANGUAGE_OPTION_COUNT * 34;
}
