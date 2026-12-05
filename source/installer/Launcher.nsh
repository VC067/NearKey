!include "FileFunc.nsh"
!include "nsDialogs.nsh"

!define ENABLE_ARGUMENT "/NEARKEY-ENABLE"

Var EnableMode
Var LauncherDialog
Var LauncherStatus
Var EnableButton
Var SettingsButton
Var RemoveButton
Var SetupMutex

!macro ReserveSetup
  System::Call 'kernel32::CreateMutexW(p 0, i 0, w "Global\NearKey.Setup") p.r1 ?e'
  Pop $0
  ${If} $1 == 0
  ${OrIf} $0 == 183
    MessageBox MB_ICONSTOP "NearKey setup or removal is already running, or could not be started."
    SetErrorLevel 1
    Abort
  ${EndIf}
  ; Keep the handle until the process exits.
  StrCpy $SetupMutex $1
!macroend

Function InitializeLauncher
  StrCpy $EnableMode 0
  ${GetParameters} $0
  ${If} $0 == "${ENABLE_ARGUMENT}"
    System::Call 'shell32::IsUserAnAdmin() i.r0'
    ${If} $0 == 0
      MessageBox MB_ICONSTOP "Administrator approval is required to enable Windows unlock."
      SetErrorLevel 1
      Abort
    ${EndIf}
    !insertmacro ReserveSetup
    StrCpy $EnableMode 1
    SetSilent silent
  ${EndIf}
FunctionEnd

Function LauncherPage
  nsDialogs::Create 1018
  Pop $LauncherDialog
  ${If} $LauncherDialog == error
    Abort
  ${EndIf}

  GetDlgItem $0 $HWNDPARENT 1
  ShowWindow $0 ${SW_HIDE}
  GetDlgItem $0 $HWNDPARENT 2
  ${NSD_SetText} $0 "Close"

  ${NSD_CreateLabel} 0 2u 100% 20u ""
  Pop $LauncherStatus

  ${NSD_CreateButton} 0 28u 100% 20u "Enable Windows unlock"
  Pop $EnableButton
  ${NSD_OnClick} $EnableButton EnableNearKey

  ${NSD_CreateButton} 0 53u 100% 20u "Open settings"
  Pop $SettingsButton
  ${NSD_OnClick} $SettingsButton OpenSettings

  ${NSD_CreateButton} 0 78u 100% 20u "Remove NearKey"
  Pop $RemoveButton
  ${NSD_OnClick} $RemoveButton RemoveNearKey

  Call UpdateLauncherStatus
  ${NSD_CreateTimer} UpdateLauncherStatus 1000
  nsDialogs::Show
  ${NSD_KillTimer} UpdateLauncherStatus
FunctionEnd

Function UpdateLauncherStatus
  SetRegView 64
  ReadRegStr $0 HKLM "${APP_KEY}" "UninstallString"
  ${If} $0 == ""
    ${NSD_SetText} $LauncherStatus "Enable Windows unlock, then pair your Android phone."
    EnableWindow $EnableButton 1
    EnableWindow $SettingsButton 0
    EnableWindow $RemoveButton 0
  ${Else}
    ReadRegStr $0 HKLM "${APP_KEY}" "DisplayVersion"
    ${If} $0 == "${APP_VERSION}"
      ${NSD_SetText} $LauncherStatus "NearKey is installed. Open settings to pair your phone."
    ${Else}
      ${NSD_SetText} $LauncherStatus "NearKey $0 is installed. Remove it, then enable this version."
    ${EndIf}
    EnableWindow $EnableButton 0
    EnableWindow $SettingsButton 0
    EnableWindow $RemoveButton 0
    ${If} ${FileExists} "$INSTDIR\NearKeySettings.exe"
      EnableWindow $SettingsButton 1
    ${EndIf}
    ${If} ${FileExists} "$INSTDIR\Uninstall.exe"
      EnableWindow $RemoveButton 1
    ${EndIf}
  ${EndIf}
FunctionEnd

Function EnableNearKey
  Pop $0
  ClearErrors
  ExecShell "runas" "$EXEPATH" "${ENABLE_ARGUMENT}" SW_SHOWNORMAL
  IfErrors 0 +2
    MessageBox MB_ICONINFORMATION "Windows unlock is disabled. Approve the Windows prompt to enable it."
  Call UpdateLauncherStatus
FunctionEnd

Function OpenSettings
  Pop $0
  ClearErrors
  ExecShell "open" "$INSTDIR\NearKeySettings.exe" "" SW_SHOWNORMAL
  IfErrors 0 +2
    MessageBox MB_ICONINFORMATION "NearKey Settings was not opened."
FunctionEnd

Function RemoveNearKey
  Pop $0
  ClearErrors
  ExecShell "runas" "$INSTDIR\Uninstall.exe" "" SW_SHOWNORMAL
  IfErrors 0 +2
    MessageBox MB_ICONINFORMATION "NearKey is still installed. Approve the Windows prompt to remove it."
FunctionEnd

Function un.onInit
  StrCpy $INSTDIR "$PROGRAMFILES64\NearKey"
  System::Call 'shell32::IsUserAnAdmin() i.r0'
  ${If} $0 == 0
    ClearErrors
    ExecShell "runas" "$INSTDIR\Uninstall.exe" "" SW_SHOWNORMAL
    IfErrors 0 +2
      MessageBox MB_ICONINFORMATION "Administrator approval is required to remove NearKey."
    Quit
  ${EndIf}
  !insertmacro ReserveSetup
FunctionEnd
