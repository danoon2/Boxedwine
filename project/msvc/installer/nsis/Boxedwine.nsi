; Copyright (C) 2026 The Boxedwine Team
; SPDX-License-Identifier: GPL-2.0-or-later
; Build with ../build.ps1 from the two matching Windows deployments.
Unicode true
RequestExecutionLevel user
ManifestSupportedOS all
SetCompressor lzma
AllowSkipFiles off
!include MUI2.nsh
!include x64.nsh
!include WinVer.nsh

!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\Boxedwine"
!define MUI_ICON "..\..\BoxedWine\app.ico"
!define MUI_UNICON "${MUI_ICON}"
Name "Boxedwine ${RELEASE}"
OutFile "${OUTPUT}"
InstallDir "$LOCALAPPDATA\Programs\Boxedwine"
InstallDirRegKey HKCU "${UNINSTALL_KEY}" "InstallLocation"
VIProductVersion "${FILEVERSION}"
VIAddVersionKey "ProductName" "Boxedwine"
VIAddVersionKey "ProductVersion" "${RELEASE}"
VIAddVersionKey "FileVersion" "${FILEVERSION}"
VIAddVersionKey "FileDescription" "Boxedwine ${RELEASE} Setup"
VIAddVersionKey "LegalCopyright" "Copyright 2026 The Boxedwine Team"

!define MUI_WELCOMEPAGE_TEXT "Setup includes Boxedwine and the Wine filesystem.$\r$\n$\r$\nIf the .NET 10 Desktop Runtime is missing, setup will download it from Microsoft and ask for administrator permission to install it.$\r$\n$\r$\nClose Boxedwine before continuing."
!insertmacro MUI_PAGE_WELCOME
!define MUI_COMPONENTSPAGE_NODESC
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_REBOOTLATER_DEFAULT
!define MUI_FINISHPAGE_RUN "$INSTDIR\Boxedwine.exe"
!insertmacro MUI_PAGE_FINISH
!define MUI_UNCONFIRMPAGE_TEXT_TOP "Setup will remove Boxedwine. Your library, installed apps, saves, Wine packages and the shared .NET runtime will be kept."
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Var NativeArch
Var DotNet

Function .onInit
  ${If} ${AtLeastWin10}
    ${If} ${IsNativeARM64}
      StrCpy $NativeArch "arm64"
      Return
    ${ElseIf} ${IsNativeAMD64}
      StrCpy $NativeArch "x64"
      Return
    ${EndIf}
  ${EndIf}
  MessageBox MB_ICONSTOP|MB_OK "Boxedwine ${RELEASE} Setup requires x64 or Arm64 Windows 10 or later." /SD IDOK
  Abort
FunctionEnd

Function CheckDesktopRuntime
  ; The global dotnet registration uses the 32-bit view, with one key per
  ; architecture. Never use PATH, which may point to emulated x64 on Arm64.
  SetRegView 32
  ReadRegStr $DotNet HKLM "SOFTWARE\dotnet\Setup\InstalledVersions\$NativeArch" "InstallLocation"
  ${If} $DotNet == ""
    StrCpy $DotNet "$PROGRAMFILES64\dotnet"
  ${EndIf}
  StrCpy $DotNet "$DotNet\dotnet.exe"
  nsExec::Exec '"$DotNet" "$PLUGINSDIR\InstallWine.dll" --probe $NativeArch'
  Pop $0
FunctionEnd

Function EnsureDesktopRuntime
  Call CheckDesktopRuntime
  ${If} $0 == 0
    DetailPrint "Using the installed .NET 10 Desktop Runtime ($NativeArch)"
    Return
  ${EndIf}
  File "download-runtime.ps1"
  download:
  DetailPrint "Downloading and verifying Microsoft .NET 10 Desktop Runtime ($NativeArch)..."
  nsExec::ExecToStack '"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File "$PLUGINSDIR\download-runtime.ps1" -Architecture $NativeArch'
  Pop $0
  Pop $1
  ${If} $0 != 0
  ${OrIfNot} ${FileExists} "$PLUGINSDIR\DesktopRuntime.exe"
    MessageBox MB_ICONSTOP|MB_RETRYCANCEL "Could not download or verify .NET 10 Desktop Runtime ($NativeArch).$\r$\n$1$\r$\n$\r$\nCheck your connection and retry, or install the Desktop Runtime from https://dotnet.microsoft.com/download/dotnet/10.0 and run setup again." /SD IDCANCEL IDRETRY download
    Abort
  ${EndIf}
  DetailPrint "Installing Microsoft .NET 10 Desktop Runtime ($NativeArch)"
  ; Elevate only Microsoft's signed installer. Keep Boxedwine and its
  ; library under the original user even with alternate UAC credentials.
  ClearErrors
  ExecShellWait "runas" "$PLUGINSDIR\DesktopRuntime.exe" "/install /quiet /norestart" SW_SHOWNORMAL $0
  ${If} ${Errors}
    MessageBox MB_ICONSTOP|MB_OK "Could not start .NET setup. Allow the administrator prompt and try again." /SD IDOK
    Abort
  ${ElseIf} $0 == 3010
    SetRebootFlag true
  ${ElseIf} $0 != 0
    MessageBox MB_ICONSTOP|MB_OK "Microsoft .NET setup failed (code $0). Install the .NET 10 Desktop Runtime for $NativeArch and run setup again." /SD IDOK
    Abort
  ${EndIf}
  Call CheckDesktopRuntime
  ${If} $0 != 0
    MessageBox MB_ICONSTOP|MB_OK "The .NET 10 Desktop Runtime for $NativeArch is still unavailable. Restart Windows and run setup again." /SD IDOK
    Abort
  ${EndIf}
FunctionEnd

Section "Boxedwine and Wine filesystem (required)"
  SectionIn RO
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  File "${WORK}\helper\InstallWine.dll"
  File "${WORK}\helper\InstallWine.deps.json"
  File "${WORK}\helper\InstallWine.runtimeconfig.json"
  File "${WORK}\helper\Boxedwine.Library.dll"
  Call EnsureDesktopRuntime

  SetOutPath "$PLUGINSDIR\WindowsSupport"
  File "${DEPLOY}\Win64\Resources\WindowsSupport\packages.json"
  SetOutPath "$PLUGINSDIR"
  SetCompress off
  File /oname=wine.zip "${WINE}"
  SetCompress auto
  DetailPrint "Verifying and importing the Wine filesystem into your library..."
  nsExec::ExecToStack '"$DotNet" "$PLUGINSDIR\InstallWine.dll"'
  Pop $0
  Pop $1
  ${If} $0 != 0
    MessageBox MB_ICONSTOP|MB_OK "Could not install the Wine filesystem.$\r$\n$1" /SD IDOK
    Abort
  ${EndIf}

  SetOutPath "$INSTDIR"
  ${If} $NativeArch == "arm64"
    File /r "${DEPLOY}\WinARM64\*.*"
  ${Else}
    File /r "${DEPLOY}\Win64\*.*"
  ${EndIf}
  SetOutPath "$INSTDIR"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateShortcut "$SMPROGRAMS\Boxedwine.lnk" "$INSTDIR\Boxedwine.exe"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayName" "Boxedwine"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayVersion" "${RELEASE}"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "Publisher" "The Boxedwine Team"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "URLInfoAbout" "https://boxedwine.org/"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\Boxedwine.exe"
  WriteRegStr HKCU "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoRepair" 1
SectionEnd

Section /o "Desktop shortcut"
  CreateShortcut "$DESKTOP\Boxedwine.lnk" "$INSTDIR\Boxedwine.exe"
  WriteRegDWORD HKCU "${UNINSTALL_KEY}" "DesktopShortcut" 1
SectionEnd

Function .onInstSuccess
  ${If} ${RebootFlag}
    SetErrorLevel 3010
  ${EndIf}
FunctionEnd

Section "Uninstall"
  ReadRegDWORD $0 HKCU "${UNINSTALL_KEY}" "DesktopShortcut"
  ${If} $0 == 1
    Delete "$DESKTOP\Boxedwine.lnk"
  ${EndIf}
  Delete "$SMPROGRAMS\Boxedwine.lnk"
  DeleteRegKey HKCU "${UNINSTALL_KEY}"
  ${If} ${IsNativeARM64}
    !include "${WORK}\remove-ARM64.nsh"
  ${Else}
    !include "${WORK}\remove-x64.nsh"
  ${EndIf}
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd
