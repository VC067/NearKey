Unicode true
!include "LogicLib.nsh"
!include "x64.nsh"
!include "WinVer.nsh"

!ifndef PAYLOAD_DIR
  !error "Pass /DPAYLOAD_DIR with the path to the staged NearKey files."
!endif
!ifndef OUTPUT_FILE
  !define OUTPUT_FILE "NearKey-Setup-x64.exe"
!endif

!define APP_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\NearKey"
!define APP_VERSION "0.1.3"
!define CLSID "{BEAA18D8-24E4-46B1-AE3B-F3327F29C825}"
!define PROVIDER_KEY "Software\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\${CLSID}"
!define CLASS_KEY "Software\Classes\CLSID\${CLSID}"

OutFile "${OUTPUT_FILE}"
InstallDir "$PROGRAMFILES64\NearKey"
SetCompressor /SOLID lzma
CRCCheck force
ShowInstDetails show
VIProductVersion "${APP_VERSION}.0"
VIAddVersionKey "ProductName" "NearKey"
VIAddVersionKey "FileVersion" "${APP_VERSION}"
VIAddVersionKey "ProductVersion" "${APP_VERSION}"
VIAddVersionKey "LegalCopyright" "NearKey contributors"

!ifdef NEARKEY_LAUNCHER
  Name "NearKey"
  RequestExecutionLevel user
  VIAddVersionKey "FileDescription" "NearKey Launcher"
  !include "Launcher.nsh"
  Page custom LauncherPage
!else
  Name "NearKey Prototype"
  RequestExecutionLevel admin
  VIAddVersionKey "FileDescription" "NearKey Prototype Setup"
  Page license
  LicenseData "../LICENSE"
!endif
Page instfiles
UninstPage uninstConfirm
UninstPage instfiles

Function .onInit
  ${IfNot} ${IsNativeAMD64}
    MessageBox MB_ICONSTOP "NearKey requires Windows 11 x64."
    Abort
  ${EndIf}
  StrCpy $INSTDIR "$PROGRAMFILES64\NearKey"
  SetRegView 64
  ReadRegDWORD $0 HKLM "Software\Microsoft\Windows NT\CurrentVersion" "CurrentMajorVersionNumber"
  ReadRegStr $1 HKLM "Software\Microsoft\Windows NT\CurrentVersion" "CurrentBuildNumber"
  ${If} $0 < 10
  ${OrIf} $1 < 22000
    MessageBox MB_ICONSTOP "NearKey requires Windows 11 x64."
    Abort
  ${EndIf}
  !ifdef NEARKEY_LAUNCHER
    Call InitializeLauncher
    ${If} $EnableMode != 1
      Return
    ${EndIf}
  !endif
  ReadRegStr $0 HKLM "${APP_KEY}" "UninstallString"
  ${If} $0 != ""
    MessageBox MB_ICONSTOP "Uninstall the installed NearKey prototype before installing this build."
    Abort
  ${EndIf}
  IfFileExists "$INSTDIR\*.*" 0 +3
    MessageBox MB_ICONSTOP "The NearKey installation directory already exists. Remove the prior installation and restart Windows before retrying."
    Abort
FunctionEnd

Section "NearKey"
  !ifdef NEARKEY_LAUNCHER
    ${If} $EnableMode != 1
      SetErrorLevel 1
      Abort
    ${EndIf}
  !endif
  SetRegView 64
  SetShellVarContext all
  SetOutPath "$INSTDIR"
  File "${PAYLOAD_DIR}/NearKeyService.exe"
  File "${PAYLOAD_DIR}/NearKeyProvider.dll"
  File "${PAYLOAD_DIR}/NearKeySettings.exe"
  File "../LICENSE"

  nsExec::ExecToStack '"$SYSDIR\sc.exe" create NearKey binPath= "\"$INSTDIR\NearKeyService.exe\"" start= auto DisplayName= NearKey'
  Pop $0
  Pop $1
  ${If} $0 != 0
    Goto files_failed
  ${EndIf}
  nsExec::ExecToStack '"$SYSDIR\sc.exe" start NearKey'
  Pop $0
  Pop $1
  ${If} $0 != 0
    Goto service_failed
  ${EndIf}

  ClearErrors
  WriteRegStr HKLM "${CLASS_KEY}" "" "NearKey"
  WriteRegStr HKLM "${CLASS_KEY}\InprocServer32" "" "$INSTDIR\NearKeyProvider.dll"
  WriteRegStr HKLM "${CLASS_KEY}\InprocServer32" "ThreadingModel" "Apartment"
  WriteRegStr HKLM "${PROVIDER_KEY}" "" "NearKey"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  WriteRegStr HKLM "${APP_KEY}" "DisplayName" "NearKey Prototype"
  WriteRegStr HKLM "${APP_KEY}" "DisplayVersion" "${APP_VERSION}"
  WriteRegStr HKLM "${APP_KEY}" "UninstallString" '$\"$INSTDIR\Uninstall.exe$\"'
  WriteRegDWORD HKLM "${APP_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${APP_KEY}" "NoRepair" 1
  CreateShortCut "$SMPROGRAMS\NearKey Settings.lnk" "$INSTDIR\NearKeySettings.exe"
  IfErrors service_failed installed

  service_failed:
    DeleteRegKey HKLM "${PROVIDER_KEY}"
    DeleteRegKey HKLM "${CLASS_KEY}"
    DeleteRegKey HKLM "${APP_KEY}"
    Delete "$SMPROGRAMS\NearKey Settings.lnk"
    nsExec::Exec '"$SYSDIR\sc.exe" stop NearKey'
    Pop $1
    nsExec::Exec '"$SYSDIR\sc.exe" delete NearKey'
    Pop $1
  files_failed:
    DetailPrint "Could not complete NearKey installation. Details: $0"
    Delete /REBOOTOK "$INSTDIR\NearKeyService.exe"
    Delete /REBOOTOK "$INSTDIR\NearKeyProvider.dll"
    Delete /REBOOTOK "$INSTDIR\NearKeySettings.exe"
    Delete "$INSTDIR\LICENSE"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir /REBOOTOK "$INSTDIR"
    SetErrorLevel 1
    !ifdef NEARKEY_LAUNCHER
      MessageBox MB_ICONSTOP "NearKey could not enable Windows unlock. If you just removed it, restart Windows and try again."
    !endif
    Abort
  installed:
    !ifdef NEARKEY_LAUNCHER
      ClearErrors
      Exec '"$INSTDIR\NearKeySettings.exe"'
      IfErrors 0 +2
        MessageBox MB_ICONINFORMATION "Windows unlock is enabled. Open NearKey Settings to pair your phone."
    !endif
SectionEnd

Section "Uninstall"
  SetRegView 64
  SetShellVarContext all
  DeleteRegKey HKLM "${PROVIDER_KEY}"
  DeleteRegKey HKLM "${CLASS_KEY}"
  nsExec::Exec '"$SYSDIR\sc.exe" stop NearKey'
  Pop $0
  nsExec::Exec '"$SYSDIR\sc.exe" delete NearKey'
  Pop $0
  DeleteRegKey HKLM "Software\NearKey"
  DeleteRegKey HKLM "${APP_KEY}"
  Delete "$SMPROGRAMS\NearKey Settings.lnk"
  Delete /REBOOTOK "$INSTDIR\NearKeyProvider.dll"
  Delete /REBOOTOK "$INSTDIR\NearKeyService.exe"
  Delete /REBOOTOK "$INSTDIR\NearKeySettings.exe"
  Delete "$INSTDIR\LICENSE"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir /REBOOTOK "$INSTDIR"
SectionEnd
