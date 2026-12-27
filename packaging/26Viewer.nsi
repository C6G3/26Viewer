; 26Viewer installer (NSIS 3). Built by `cmake --build --preset release --target installer`
; (cmake/Package.cmake), which passes:
;   VERSION   e.g. 0.2.0
;   STAGE     the app installed into a clean folder (cmake --install)
;   FILES     the uninstall list: one Delete / RMDir line per file and folder in STAGE
;   ICON      the app's .ico
;   LICENSE   the licence text
;   OUTFILE   the setup .exe to write
;
; Installs for the current user only (%LOCALAPPDATA%\Programs\26Viewer): no administrator
; prompt. The uninstaller removes exactly the files it installed, never a whole folder.
; Settings (%APPDATA%\26Viewer) and the game's backup folders are left alone.
;
; 26Viewer updates itself with it (src/app/Updater.cpp):
;   setup.exe /UPDATE /PID=<number> /ARGS='<for 26Viewer>' /D=<folder>
; waits until that process has ended, asks nothing, and starts the new version.

Unicode true
ManifestDPIAware true
SetCompressor /SOLID lzma
RequestExecutionLevel user

!ifndef APP
    !define APP "26Viewer"
!endif
!define PUBLISHER "Wamburu Gakinya"
!define WEBSITE "https://github.com/C6G3/26Viewer"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP}"

Name "${APP} ${VERSION}"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Programs\${APP}"
InstallDirRegKey HKCU "${UNINST_KEY}" "InstallLocation"
BrandingText "${APP} ${VERSION}"

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${APP}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "FileDescription" "${APP} setup"
VIAddVersionKey "CompanyName" "${PUBLISHER}"
VIAddVersionKey "LegalCopyright" "MIT License"

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "FileFunc.nsh"
!include "Sections.nsh"

!define MUI_ICON "${ICON}"
!define MUI_UNICON "${ICON}"
!define MUI_ABORTWARNING
!define MUI_COMPONENTSPAGE_NODESC
!define MUI_FINISHPAGE_RUN "$INSTDIR\26Viewer.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Start ${APP}"

Var IsUpdate  ; 1: started by 26Viewer itself
Var Arguments ; for the new version, then

; An update only shows how it goes.
!define MUI_PAGE_CUSTOMFUNCTION_PRE SkipInUpdate
!insertmacro MUI_PAGE_WELCOME
!define MUI_PAGE_CUSTOMFUNCTION_PRE SkipInUpdate
!insertmacro MUI_PAGE_LICENSE "${LICENSE}"
!define MUI_PAGE_CUSTOMFUNCTION_PRE SkipInUpdate
!insertmacro MUI_PAGE_COMPONENTS
!define MUI_PAGE_CUSTOMFUNCTION_PRE SkipInUpdate
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_PAGE_CUSTOMFUNCTION_PRE SkipInUpdate
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Section "${APP} (required)" SecApp
    SectionIn RO
    ; An earlier installation is uninstalled first, so no old files stay behind.
    ReadRegStr $0 HKCU "${UNINST_KEY}" "InstallLocation"
    ${If} $0 != ""
    ${AndIf} ${FileExists} "$0\Uninstall.exe"
        DetailPrint "Removing the earlier installation in $0"
        ExecWait '"$0\Uninstall.exe" /S _?=$0'
        Delete "$0\Uninstall.exe"
        ; What an AI assistant still has running can't be deleted, but it can be moved. 26Viewer clears it away
        ; when it starts (core/SelfUpdate.hpp).
        ${If} ${FileExists} "$0\26viewer-cli.exe"
            CreateDirectory "$0\.26Viewer-update\old"
            FindFirst $1 $2 "$0\*.*"
            ${DoWhile} $2 != ""
                ${GetFileExt} "$2" $3
                ${If} $3 == "exe"
                ${OrIf} $3 == "dll"
                    Rename "$0\$2" "$0\.26Viewer-update\old\$2"
                ${EndIf}
                FindNext $1 $2
            ${Loop}
            FindClose $1
        ${EndIf}
        RMDir "$0"
    ${EndIf}

    SetOutPath "$INSTDIR"
    File /r "${STAGE}\*.*"
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    CreateShortcut "$SMPROGRAMS\${APP}.lnk" "$INSTDIR\26Viewer.exe"

    ; Settings > Apps > Installed apps
    WriteRegStr HKCU "${UNINST_KEY}" "DisplayName" "${APP}"
    WriteRegStr HKCU "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
    WriteRegStr HKCU "${UNINST_KEY}" "Publisher" "${PUBLISHER}"
    WriteRegStr HKCU "${UNINST_KEY}" "URLInfoAbout" "${WEBSITE}"
    WriteRegStr HKCU "${UNINST_KEY}" "DisplayIcon" "$INSTDIR\26Viewer.exe"
    WriteRegStr HKCU "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${UNINST_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKCU "${UNINST_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegDWORD HKCU "${UNINST_KEY}" "NoModify" 1
    WriteRegDWORD HKCU "${UNINST_KEY}" "NoRepair" 1
    ${GetSize} "$INSTDIR" "/S=0K" $1 $2 $3
    WriteRegDWORD HKCU "${UNINST_KEY}" "EstimatedSize" $1
SectionEnd

Section "Desktop shortcut" SecDesktop
    CreateShortcut "$DESKTOP\${APP}.lnk" "$INSTDIR\26Viewer.exe"
SectionEnd

Section "-Start it again"
    ${If} $IsUpdate == 1
        SetAutoClose true
        Exec '"$INSTDIR\26Viewer.exe" $Arguments'
    ${EndIf}
SectionEnd

Function .onInit
    ${GetParameters} $0
    ClearErrors
    ${GetOptions} $0 "/UPDATE" $1
    ${If} ${Errors}
        Return
    ${EndIf}
    StrCpy $IsUpdate 1
    ClearErrors
    ${GetOptions} $0 "/ARGS=" $Arguments
    ${If} ${Errors}
        StrCpy $Arguments ""
    ${EndIf}
    ; The desktop shortcut only if there is one.
    ${IfNot} ${FileExists} "$DESKTOP\${APP}.lnk"
        !insertmacro UnselectSection ${SecDesktop}
    ${EndIf}
    ; Until the 26Viewer that started this has ended (SYNCHRONIZE; a minute at most).
    ClearErrors
    ${GetOptions} $0 "/PID=" $1
    ${IfNot} ${Errors}
        System::Call 'kernel32::OpenProcess(i 0x100000, i 0, i r1) p .r2'
        ${If} $2 <> 0
            System::Call 'kernel32::WaitForSingleObject(p r2, i 60000)'
            System::Call 'kernel32::CloseHandle(p r2)'
        ${EndIf}
    ${EndIf}
FunctionEnd

Function SkipInUpdate
    ${If} $IsUpdate == 1
        Abort
    ${EndIf}
FunctionEnd

Section "Uninstall"
    !include "${FILES}"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"
    Delete "$SMPROGRAMS\${APP}.lnk"
    Delete "$DESKTOP\${APP}.lnk"
    DeleteRegKey HKCU "${UNINST_KEY}"
SectionEnd
