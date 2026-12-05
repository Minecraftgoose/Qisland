; Qisland.nsi — NSIS 3.x 安装包

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "WordFunc.nsh"        ; ${VersionCompare}

!define MUI_ICON    "..\src\qisland.ico"
!define MUI_UNICON  "..\src\qisland.ico"

!define APPNAME      "Qisland"
!define APPVERSION   "0.3.8"
!define APPVERSION4  "0.3.8.0"
!define UNINSTKEY    "Software\Microsoft\Windows\CurrentVersion\Uninstall\Qisland"
!define RUNKEY       "Software\Microsoft\Windows\CurrentVersion\Run"
!define WNDCLASS     "QislandLayeredClass"
!define SRCDIR       "..\..\软件\Qisland"

Var /GLOBAL OldRunValue
Var /GLOBAL UpgradeMode
Var /GLOBAL OldVersion
Var /GLOBAL OldInstDir
Var /GLOBAL FontKeep          ; 升级时临时备份的 OPPO 字体（旧卸载器会清空 assets）

Name "${APPNAME} v${APPVERSION}"
OutFile "..\..\软件\Qisland-${APPVERSION}-Setup.exe"
InstallDir "$LOCALAPPDATA\Qisland"
InstallDirRegKey HKCU "${UNINSTKEY}" "InstallLocation"
RequestExecutionLevel user
SetCompressor /SOLID lzma
Unicode true
BrandingText "${APPNAME} v${APPVERSION}"
ShowInstDetails show
ShowUninstDetails show

; 安装包自身的版本资源
VIProductVersion "${APPVERSION4}"
VIFileVersion    "${APPVERSION4}"
VIAddVersionKey /LANG=1033 "ProductName"      "${APPNAME}"
VIAddVersionKey /LANG=1033 "ProductVersion"   "${APPVERSION}"
VIAddVersionKey /LANG=1033 "FileVersion"      "${APPVERSION}"
VIAddVersionKey /LANG=1033 "FileDescription"  "${APPNAME} Setup"
VIAddVersionKey /LANG=1033 "CompanyName"      "Qisland"
VIAddVersionKey /LANG=1033 "LegalCopyright"   "See LICENSE and LICENSES"

; MUI2 页面
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\Qisland.exe"
!insertmacro MUI_PAGE_WELCOME
!define MUI_PAGE_CUSTOMFUNCTION_PRE UpgradeDirPagePre
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "SimpChinese"
!insertmacro MUI_LANGUAGE "English"

; .onInit —— 只读检测，用户确认安装前不改动系统
Function .onInit
  StrCpy $UpgradeMode 0
  StrCpy $OldVersion ""
  StrCpy $OldInstDir ""
  StrCpy $OldRunValue ""

  System::Call 'user32::FindWindowW(t "${WNDCLASS}", i 0) i .r0'
  ${If} $0 != 0
    MessageBox MB_OK|MB_ICONSTOP \
      "Qisland 正在运行，请先通过托盘图标退出，再安装或升级。"
    Abort
  ${EndIf}

  ReadRegStr $R0 HKCU "${UNINSTKEY}" "DisplayVersion"
  ${If} $R0 == ""
    Return
  ${EndIf}

  ${VersionCompare} "${APPVERSION}" "$R0" $R1
  ${If} $R1 == 2
    MessageBox MB_OK|MB_ICONSTOP \
      "已安装更新的版本 $R0，不能降级安装 ${APPVERSION}。"
    Abort
  ${ElseIf} $R1 == 0
    MessageBox MB_YESNO|MB_ICONQUESTION \
      "已安装相同版本 Qisland ${APPVERSION}，是否重新安装？" IDYES do_upgrade
    Abort
  ${EndIf}

do_upgrade:
  StrCpy $UpgradeMode 1
  StrCpy $OldVersion $R0
  ReadRegStr $OldInstDir HKCU "${UNINSTKEY}" "InstallLocation"
  ${If} $OldInstDir == ""
    StrCpy $OldInstDir $INSTDIR
  ${EndIf}
  StrCpy $INSTDIR $OldInstDir
  ReadRegStr $OldRunValue HKCU "${RUNKEY}" "Qisland"
FunctionEnd

; 升级时沿用原目录，跳过目录选择页
Function UpgradeDirPagePre
  ${If} $UpgradeMode != 1
    Return
  ${EndIf}
  StrCpy $INSTDIR $OldInstDir
  ${If} $OldVersion == "${APPVERSION}"
    MessageBox MB_OK|MB_ICONINFORMATION \
      "已安装 Qisland ${APPVERSION}，将在原目录重新安装：$\r$\n$INSTDIR"
  ${Else}
    MessageBox MB_OK|MB_ICONINFORMATION \
      "检测到已安装 Qisland v$OldVersion，将升级到 v${APPVERSION}。$\r$\n沿用原安装目录：$\r$\n$INSTDIR"
  ${EndIf}
  Abort
FunctionEnd

; 清理历史版本遗留的废弃文件
Function CleanLegacyFiles
  Delete "$INSTDIR\uninst.exe"                 ; 旧卸载器
  Delete "$INSTDIR\README.md"
  Delete "$INSTDIR\preview.png"
  Delete "$INSTDIR\assets\圆形图标.ico"
  Delete "$INSTDIR\assets\白色黑边.ico"
  Delete "$INSTDIR\assets\白色黑边_透明.png"
  Delete "$INSTDIR\assets\透明圆形.png"
  Delete "$INSTDIR\assets\ATTRIBUTION.txt"
  Delete "$INSTDIR\assets\Apache-2.0.txt"
  Delete "$INSTDIR\LICENSES\Apache-2.0.txt"
  Delete "$INSTDIR\assets\Font-Awesome-Free-License.txt"
  Delete "$INSTDIR\assets\MIT-lunar-javascript.txt"
  Delete "$INSTDIR\assets\NOTICE-lunar-calendar.txt"
  Delete "$INSTDIR\assets\OPPO-Sans-4.0-License-Notice.txt"
  Delete "$INSTDIR\assets\LICENSE-lunar-calendar.txt"
  Delete "$INSTDIR\assets\LICENSE-MIT-lunar.txt"
  Delete "$INSTDIR\assets\LICENSE.txt"
  Delete "$INSTDIR\assets\OPPO Sans 4.0 License Notice.txt"
FunctionEnd

; 主安装节
Section "!${APPNAME}" SEC_MAIN
  SectionIn RO

  ${If} $UpgradeMode == 1
    DetailPrint "Qisland 更新：v$OldVersion -> v${APPVERSION}"
    DetailPrint "沿用安装目录：$INSTDIR"
    ; 旧卸载器会 Delete "$INSTDIR\assets\*.*"，而 OPPO 字体正好在这里
    ; （默认 InstallDir 就是 %LOCALAPPDATA%\Qisland）。先备份，装完放回，
    ; 否则每次升级都会把 22 MB 字体删掉再重新下载一遍。
    StrCpy $FontKeep ""
    IfFileExists "$OldInstDir\assets\OPPO Sans 4.0.ttf" 0 font_backup_done
    InitPluginsDir
    CreateDirectory "$PLUGINSDIR\fontkeep"
    CopyFiles /SILENT /FILESONLY "$OldInstDir\assets\OPPO Sans 4.0.ttf" "$PLUGINSDIR\fontkeep"
    StrCpy $FontKeep "$PLUGINSDIR\fontkeep\OPPO Sans 4.0.ttf"
font_backup_done:
    IfFileExists "$OldInstDir\uninst.exe" 0 legacy_done
    InitPluginsDir
    Delete "$PLUGINSDIR\QislandOldUninst.exe"
    CopyFiles /SILENT "$OldInstDir\uninst.exe" "$PLUGINSDIR\QislandOldUninst.exe"
    IfErrors legacy_fail 0
    ExecWait '"$PLUGINSDIR\QislandOldUninst.exe" /S _?=$OldInstDir' $R3
    Delete "$PLUGINSDIR\QislandOldUninst.exe"
    ${If} $R3 != 0
      MessageBox MB_OK|MB_ICONSTOP \
        "旧版本卸载失败（退出码 $R3）。为避免新旧文件混在一起，安装已中止；请手动卸载后重试。"
      Abort
    ${EndIf}
    Delete "$OldInstDir\uninst.exe"
    DeleteRegKey HKCU "${UNINSTKEY}"
    Goto legacy_done

legacy_fail:
    MessageBox MB_OK|MB_ICONSTOP \
      "无法准备旧版本卸载程序，安装已中止；请手动卸载旧版后重试。"
    Abort
  ${EndIf}

legacy_done:
  SetOutPath "$INSTDIR"
  Call CleanLegacyFiles
  SetOverwrite on

  File "${SRCDIR}\Qisland.exe"
  File "${SRCDIR}\*.dll"              ; libcurl 及 MSYS2 运行时 DLL
  File "${SRCDIR}\LICENSE"           ; Apache-2.0 

  SetOutPath "$INSTDIR\assets"
  File "${SRCDIR}\assets\fa-solid-900.ttf"
  File "${SRCDIR}\assets\notice.wav"
  ; 把升级前备份的 OPPO 字体放回；全新安装 / 没备份过则跳过，
  ; 由程序首次启动自行下载。卸载时仍照常清理，不影响卸载语义。
  StrCmp $FontKeep "" font_restore_done
  IfFileExists "$FontKeep" 0 font_restore_done
  CopyFiles /SILENT /FILESONLY "$FontKeep" "$INSTDIR\assets"
font_restore_done:

  ; 铃声目录与 exe 平级，用户可自行往里放音频；升级时用同名覆盖内置文件，
  ; 其余用户文件一律不动。
  SetOutPath "$INSTDIR\bell"
  File "${SRCDIR}\bell\a1.mp3"

  SetOutPath "$INSTDIR\LICENSES"
  File "${SRCDIR}\LICENSES\ATTRIBUTION.txt"
  File "${SRCDIR}\LICENSES\Font-Awesome-Free-License.txt"
  File "${SRCDIR}\LICENSES\MIT-lunar-javascript.txt"
  File "${SRCDIR}\LICENSES\NOTICE-lunar-calendar.txt"
  File "${SRCDIR}\LICENSES\OPPO-Sans-4.0-License-Notice.txt"
  File "${SRCDIR}\LICENSES\ISC-quirc.txt"
  File "${SRCDIR}\LICENSES\LICENSE-libcurl.txt"

  WriteUninstaller "$INSTDIR\uninst.exe"

  DeleteRegKey HKCU "${UNINSTKEY}"
  WriteRegStr   HKCU "${UNINSTKEY}" "DisplayName"          "${APPNAME}"
  WriteRegStr   HKCU "${UNINSTKEY}" "DisplayVersion"       "${APPVERSION}"
  WriteRegStr   HKCU "${UNINSTKEY}" "Publisher"            "Qisland"
  WriteRegStr   HKCU "${UNINSTKEY}" "DisplayIcon"          "$INSTDIR\Qisland.exe,0"
  WriteRegStr   HKCU "${UNINSTKEY}" "InstallLocation"      "$INSTDIR"
  WriteRegStr   HKCU "${UNINSTKEY}" "UninstallString"      '"$INSTDIR\uninst.exe"'
  WriteRegStr   HKCU "${UNINSTKEY}" "QuietUninstallString" '"$INSTDIR\uninst.exe" /S'
  WriteRegDWORD HKCU "${UNINSTKEY}" "NoModify"             1
  WriteRegDWORD HKCU "${UNINSTKEY}" "NoRepair"             1

  ${If} $OldRunValue != ""
    WriteRegStr HKCU "${RUNKEY}" "Qisland" '"$INSTDIR\Qisland.exe"'
  ${EndIf}

  CreateDirectory "$SMPROGRAMS\Qisland"
  CreateShortcut  "$SMPROGRAMS\Qisland\Qisland.lnk"        "$INSTDIR\Qisland.exe"
  CreateShortcut  "$SMPROGRAMS\Qisland\卸载 Qisland.lnk"   "$INSTDIR\uninst.exe"
SectionEnd

Section "Uninstall"
  Delete "$INSTDIR\Qisland.exe"
  Delete "$INSTDIR\*.dll"
  Delete "$INSTDIR\LICENSE"
  Delete "$INSTDIR\README.md"
  Delete "$INSTDIR\preview.png"
  Delete "$INSTDIR\uninst.exe"
  Delete "$INSTDIR\LICENSES\*.*"
  RMDir "$INSTDIR\LICENSES"
  Delete "$INSTDIR\assets\*.*"
  RMDir "$INSTDIR\assets"
  ; bell 目录只删内置 a1.mp3，用户放进去的音乐保留
  Delete "$INSTDIR\bell\a1.mp3"
  RMDir "$INSTDIR\bell"
  RMDir "$INSTDIR"

  Delete "$SMPROGRAMS\Qisland\Qisland.lnk"
  Delete "$SMPROGRAMS\Qisland\卸载 Qisland.lnk"
  RMDir "$SMPROGRAMS\Qisland"

  DeleteRegKey   HKCU "${UNINSTKEY}"
  DeleteRegValue HKCU "${RUNKEY}" "Qisland"
SectionEnd

Function un.onInit
  System::Call 'user32::FindWindowW(t "${WNDCLASS}", i 0) i .r0'
  ${If} $0 != 0
    MessageBox MB_OK|MB_ICONSTOP \
      "Qisland 正在运行，请先通过托盘图标退出，再卸载。"
    Abort
  ${EndIf}
FunctionEnd
