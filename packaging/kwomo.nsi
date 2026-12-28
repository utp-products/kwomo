; The Windows installer. packaging/windows.sh builds it, giving VERSION, FROM (the folder that goes in the zip) and OUT.
; It installs for one person and never asks for an administrator, so everything it writes is that person's own.
Unicode true
!include MUI2.nsh
!include x64.nsh
!include FileFunc.nsh

Name "kWomo"
OutFile "${OUT}"
InstallDir "$LOCALAPPDATA\Programs\kWomo"
InstallDirRegKey HKCU "Software\kWomo" "Folder"
RequestExecutionLevel user
ManifestDPIAware true
SetCompressor /SOLID lzma
BrandingText "Uncle Tallest Productions"
VIProductVersion "${VERSION}.0"
VIAddVersionKey ProductName "kWomo"
VIAddVersionKey CompanyName "Uncle Tallest Productions"
VIAddVersionKey FileDescription "kWomo installer"
VIAddVersionKey FileVersion "${VERSION}"
VIAddVersionKey ProductVersion "${VERSION}"
VIAddVersionKey LegalCopyright "MIT licence"

!define GONE "Software\Microsoft\Windows\CurrentVersion\Uninstall\kWomo"

!define MUI_ICON "packaging/kwomo.ico"
!define MUI_UNICON "packaging/kwomo.ico"
!define MUI_WELCOMEFINISHPAGE_BITMAP "packaging/side.bmp"
!define MUI_COMPONENTSPAGE_NODESC
!define MUI_PAGE_HEADER_TEXT "Install kWomo"
!define MUI_PAGE_HEADER_SUBTEXT "A small, quick audio player"
!define MUI_COMPONENTSPAGE_TEXT_TOP "kWomo goes in your Start menu, and Windows will offer it under Open with for MP3, FLAC, WAV, M4A, WMA and playlists. It won't take over from another player."
!define MUI_COMPONENTSPAGE_TEXT_COMPLIST " "
!define MUI_FINISHPAGE_TITLE "kWomo is ready"
!define MUI_FINISHPAGE_TEXT "You'll find it in the Start menu.$\r$\n$\r$\nTo open a song with it, right-click the song in Explorer and choose Open with."
!define MUI_FINISHPAGE_RUN "$INSTDIR\kwomo.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Open kWomo"
!insertmacro MUI_PAGE_COMPONENTS
!define MUI_PAGE_HEADER_TEXT "Where to put it"
!define MUI_PAGE_HEADER_SUBTEXT "The usual place is fine"
!define MUI_DIRECTORYPAGE_TEXT_TOP "It's installed only for you, so Windows won't ask for an administrator."
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!define MUI_PAGE_HEADER_TEXT "Remove kWomo"
!define MUI_PAGE_HEADER_SUBTEXT "Your music isn't touched"
!define MUI_COMPONENTSPAGE_TEXT_TOP "Your settings, last list, skins, modules and fetched lyrics stay, unless you choose to remove them too."
!define MUI_COMPONENTSPAGE_TEXT_COMPLIST " "
!insertmacro MUI_UNPAGE_COMPONENTS
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

; Windows won't replace a program that's running, so ask first.
!macro CLOSED un
Function ${un}Closed
    again:
    IfFileExists "$INSTDIR\kwomo.exe" 0 done
    ClearErrors
    FileOpen $0 "$INSTDIR\kwomo.exe" a
    IfErrors 0 free
    MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "kWomo is open. Close it, then choose Retry." /SD IDCANCEL IDRETRY again
    SetErrorLevel 2
    Quit
    free:
    FileClose $0
    done:
FunctionEnd
!macroend
!insertmacro CLOSED ""
!insertmacro CLOSED "un."

Function .onInit
    ${IfNot} ${RunningX64}
        MessageBox MB_OK|MB_ICONSTOP "kWomo needs a 64-bit Windows." /SD IDOK
        SetErrorLevel 2
        Quit
    ${EndIf}
FunctionEnd

; One kind of file kWomo opens. This adds it under Open with, and takes nothing over from another player.
!macro OPENS ending
    WriteRegStr HKCU "Software\Classes\Applications\kwomo.exe\SupportedTypes" "${ending}" ""
    WriteRegStr HKCU "Software\Classes\${ending}\OpenWithProgids" "kWomo.File" ""
    WriteRegStr HKCU "Software\kWomo\Capabilities\FileAssociations" "${ending}" "kWomo.File"
!macroend
!macro FORGETS ending
    DeleteRegValue HKCU "Software\Classes\${ending}\OpenWithProgids" "kWomo.File"
!macroend
!macro EACH what
    !insertmacro ${what} ".mp3"
    !insertmacro ${what} ".flac"
    !insertmacro ${what} ".wav"
    !insertmacro ${what} ".m4a"
    !insertmacro ${what} ".m4b"
    !insertmacro ${what} ".aac"
    !insertmacro ${what} ".wma"
    !insertmacro ${what} ".xspf"
    !insertmacro ${what} ".m3u"
    !insertmacro ${what} ".m3u8"
!macroend

Section "kWomo" Main
    SectionIn RO
    Call Closed
    SetOutPath "$INSTDIR"
    ClearErrors
    File /r "${FROM}/*"
    IfErrors 0 +3
        SetErrorLevel 2
        Abort "Some files couldn't be written."
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    CreateShortcut "$SMPROGRAMS\kWomo.lnk" "$INSTDIR\kwomo.exe"

    WriteRegStr HKCU "Software\kWomo" "Folder" "$INSTDIR"
    WriteRegStr HKCU "Software\Classes\kWomo.File" "" "Music"
    WriteRegStr HKCU "Software\Classes\kWomo.File\DefaultIcon" "" "$INSTDIR\kwomo.exe,0"
    WriteRegStr HKCU "Software\Classes\kWomo.File\shell\open\command" "" '"$INSTDIR\kwomo.exe" "%1"'
    WriteRegStr HKCU "Software\Classes\Applications\kwomo.exe" "FriendlyAppName" "kWomo"
    WriteRegStr HKCU "Software\Classes\Applications\kwomo.exe\shell\open\command" "" '"$INSTDIR\kwomo.exe" "%1"'
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\App Paths\kwomo.exe" "" "$INSTDIR\kwomo.exe"
    WriteRegStr HKCU "Software\kWomo\Capabilities" "ApplicationName" "kWomo"
    WriteRegStr HKCU "Software\kWomo\Capabilities" "ApplicationDescription" "Small, quick audio player"
    WriteRegStr HKCU "Software\RegisteredApplications" "kWomo" "Software\kWomo\Capabilities"
    !insertmacro EACH OPENS

    WriteRegStr HKCU "${GONE}" "DisplayName" "kWomo"
    WriteRegStr HKCU "${GONE}" "DisplayVersion" "${VERSION}"
    WriteRegStr HKCU "${GONE}" "DisplayIcon" "$INSTDIR\kwomo.exe"
    WriteRegStr HKCU "${GONE}" "Publisher" "Uncle Tallest Productions"
    WriteRegStr HKCU "${GONE}" "URLInfoAbout" "https://github.com/utp-products/kwomo"
    WriteRegStr HKCU "${GONE}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${GONE}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKCU "${GONE}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegDWORD HKCU "${GONE}" "NoModify" 1
    WriteRegDWORD HKCU "${GONE}" "NoRepair" 1
    ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
    IntFmt $0 "0x%08X" $0
    WriteRegDWORD HKCU "${GONE}" "EstimatedSize" "$0"
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'      ; so Explorer notices now
SectionEnd

Section /o "Put it on the desktop" Desktop
    CreateShortcut "$DESKTOP\kWomo.lnk" "$INSTDIR\kwomo.exe"
SectionEnd

Section "un.kWomo"
    SectionIn RO
    Call un.Closed
    !include "${LIST}"                       ; only the files that came with it: you may have put something of your own there
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"
    Delete "$SMPROGRAMS\kWomo.lnk"
    Delete "$DESKTOP\kWomo.lnk"
    !insertmacro EACH FORGETS
    DeleteRegKey HKCU "Software\Classes\kWomo.File"
    DeleteRegKey HKCU "Software\Classes\Applications\kwomo.exe"
    DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\App Paths\kwomo.exe"
    DeleteRegValue HKCU "Software\RegisteredApplications" "kWomo"
    DeleteRegKey HKCU "Software\kWomo"
    DeleteRegKey HKCU "${GONE}"
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
SectionEnd

Section /o "un.Everything I saved in it"
    RMDir /r "$APPDATA\kwomo"
SectionEnd
