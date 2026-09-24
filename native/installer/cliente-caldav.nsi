; NSIS installer for Cliente CalDAV Nativo
; Build: makensis -DOUTFILE=..\..\dist\Cliente-CalDAV-Nativo-Setup.exe cliente-caldav.nsi

!ifndef OUTFILE
  !define OUTFILE "Cliente-CalDAV-Nativo-Setup.exe"
!endif

!ifndef SOURCE_EXE
  !define SOURCE_EXE "..\build-mingw\ClienteCalDAV.exe"
!endif

Name "Cliente CalDAV"
OutFile "${OUTFILE}"
InstallDir "$PROGRAMFILES64\Cliente CalDAV"
InstallDirRegKey HKLM "Software\ClienteCalDAV" "InstallDir"
RequestExecutionLevel admin
Unicode true
SetCompressor /SOLID lzma

!include "MUI2.nsh"

!define MUI_ABORTWARNING
!define MUI_ICON "..\src\app.ico"
!define MUI_UNICON "..\src\app.ico"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "Spanish"
!insertmacro MUI_LANGUAGE "English"

Section "Cliente CalDAV" SecMain
  SetOutPath "$INSTDIR"
  File "${SOURCE_EXE}"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  WriteRegStr HKLM "Software\ClienteCalDAV" "InstallDir" "$INSTDIR"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\ClienteCalDAV" "DisplayName" "Cliente CalDAV"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\ClienteCalDAV" "UninstallString" "$INSTDIR\Uninstall.exe"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\ClienteCalDAV" "Publisher" "Cliente CalDAV"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\ClienteCalDAV" "DisplayIcon" "$INSTDIR\ClienteCalDAV.exe"
  CreateDirectory "$SMPROGRAMS\Cliente CalDAV"
  CreateShortCut "$SMPROGRAMS\Cliente CalDAV\Cliente CalDAV.lnk" "$INSTDIR\ClienteCalDAV.exe"
  CreateShortCut "$DESKTOP\Cliente CalDAV.lnk" "$INSTDIR\ClienteCalDAV.exe"
SectionEnd

Section "Uninstall"
  Delete "$INSTDIR\ClienteCalDAV.exe"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  Delete "$SMPROGRAMS\Cliente CalDAV\Cliente CalDAV.lnk"
  RMDir "$SMPROGRAMS\Cliente CalDAV"
  Delete "$DESKTOP\Cliente CalDAV.lnk"
  DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\ClienteCalDAV"
  DeleteRegKey HKLM "Software\ClienteCalDAV"
SectionEnd
