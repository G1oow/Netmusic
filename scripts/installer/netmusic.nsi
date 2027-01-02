; ---------------------------------------------------------------------------
; Template defines (single source for the 15 substituted placeholders)
; ---------------------------------------------------------------------------
!define T_APP_ID "{{APP_ID}}"
!define T_APP_NAME "{{APP_NAME}}"
!define T_APP_VERSION "{{APP_VERSION}}"
!define T_VERSION_QUAD "{{VERSION_QUAD}}"
!define T_APP_PUBLISHER "{{APP_PUBLISHER}}"
!define T_APP_PUBLISHER_URL "{{APP_PUBLISHER_URL}}"
!define T_APP_COMMENTS "{{APP_COMMENTS}}"
!define T_UNINSTALL_DISPLAY_NAME "{{UNINSTALL_DISPLAY_NAME}}"
!define T_SETUP_NAME "{{SETUP_NAME}}"
!define T_OUT_FILE "{{OUT_FILE}}"
!define T_ASSETS_DIR "{{ASSETS_DIR}}"


; Netmusic VST3 installer template for NSIS 3.13 (scheme A: pure nsDialogs dark full-client wizard).
; scripts/package-release.mjs substitutes the 15 placeholders below (each appears exactly once)
; and compiles a UTF-8 BOM copy with makensis. Do not add any other double-brace tokens.
Unicode true
Name "${T_APP_NAME}"
Caption "Netmusic VST3 安装程序"
OutFile "${T_OUT_FILE}"
InstallDir "$LOCALAPPDATA\Programs\Common\VST3\Netmusic"
RequestExecutionLevel user
SetCompressor /SOLID lzma
CRCCheck on
SetDatablockOptimize on
BrandingText ""
ShowInstDetails nevershow
ShowUninstDetails nevershow
Icon "${T_ASSETS_DIR}\netmusic.ico"
UninstallIcon "${T_ASSETS_DIR}\netmusic.ico"
UninstallCaption "Netmusic VST3 卸载程序"
LoadLanguageFile "${NSISDIR}\Contrib\Language files\SimpChinese.nlf"

VIProductVersion "${T_VERSION_QUAD}"
VIFileVersion "${T_VERSION_QUAD}"
VIAddVersionKey "ProductName" "${T_APP_NAME}"
VIAddVersionKey "FileDescription" "${T_APP_NAME} 安装程序"
VIAddVersionKey "CompanyName" "${T_APP_PUBLISHER}"
VIAddVersionKey "FileVersion" "${T_APP_VERSION}"
VIAddVersionKey "ProductVersion" "${T_APP_VERSION}"
VIAddVersionKey "Comments" "${T_APP_COMMENTS}"
VIAddVersionKey "OriginalFilename" "${T_SETUP_NAME}"
VIAddVersionKey "LegalCopyright" "Copyright (C) Netmusic contributors"

!include nsDialogs.nsh
!include LogicLib.nsh
!include WinMessages.nsh
!include FileFunc.nsh
!pragma warning disable 8000

!define UNINSTALL_KEY_BASE "Software\Microsoft\Windows\CurrentVersion\Uninstall"
!define FL_DEFAULT_KEY "SOFTWARE\Image-Line\Shared\Plugin search paths"

; ---------------------------------------------------------------------------
; Palette tokens. NSIS SetCtlColors takes 0x00RRGGBB (empirically verified:
; 0x00E63B2E renders #E63B2E, 0x002E3BE6 renders #2E3BE6 blue).
; ---------------------------------------------------------------------------
!define C_BG       0x000C0C0D
!define C_RAIL     0x00121214
!define C_CARD     0x00141416
!define C_ACTIVE   0x001B1B1F
!define C_GROOVE   0x0009090A
!define C_LINE     0x002A2A2E
!define C_STRONG   0x004A4A52
!define C_TEXT     0x00F3F3EF
!define C_SUB      0x00A4A4A0
!define C_DIM      0x006B6B68
!define C_ACCENT   0x00E63B2E
!define C_ACCENT2  0x00FF4F42
!define C_OK       0x0034D399
!define C_WARN     0x00F5A623
!define C_ERR      0x00EF4444
!define C_WHITE    0x00FFFFFF
!define C_DIV      0x00282424
!define C_SELCARD  0x00171518

; Static control styles: WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS|SS_NOTIFY plus extras
!define STY_L      0x54000100
!define STY_LC     0x54000301
!define STY_LE     0x54004100
!define STY_LCR    0x54000302
!define STY_LM     0x54000300
!define STY_LME    0x54004300
!define STY_BMP    0x5400010E
!define STY_EDIT   0x54010080
!define STY_MLEDIT 0x541110C4
!define STY_INFO   0x54000844
!define EX_NONE    0

!define /ifndef EM_SETREADONLY 0x00CF

; ---------------------------------------------------------------------------
; Placeholder body macros (each placeholder appears once)
; ---------------------------------------------------------------------------
!macro PRE_CLEANUP_BODY
{{NSIS_PREINSTALL_CLEANUP}}
!macroend

!macro INSTALL_FILES_BODY
{{NSIS_INSTALL_FILES}}
!macroend

!macro UNINSTALL_DELETE_BODY
{{NSIS_UNINSTALL_DELETE_LINES}}
!macroend

; ---------------------------------------------------------------------------
; Registry helper macros (installer side; use $UninstallKey / $UseHklm)
; ---------------------------------------------------------------------------
!macro WRITE_UNINSTALL_VAL NAME VALUE
  ${If} $UseHklm == 1
    WriteRegStr HKLM "$UninstallKey" ${NAME} ${VALUE}
  ${Else}
    WriteRegStr HKCU "$UninstallKey" ${NAME} ${VALUE}
  ${EndIf}
!macroend
!macro WRITE_UNINSTALL_DWORD NAME VALUE
  ${If} $UseHklm == 1
    WriteRegDWORD HKLM "$UninstallKey" ${NAME} ${VALUE}
  ${Else}
    WriteRegDWORD HKCU "$UninstallKey" ${NAME} ${VALUE}
  ${EndIf}
!macroend
!macro DELETE_UNINSTALL_VAL NAME
  ${If} $UseHklm == 1
    DeleteRegValue HKLM "$UninstallKey" ${NAME}
  ${Else}
    DeleteRegValue HKCU "$UninstallKey" ${NAME}
  ${EndIf}
!macroend
!macro DELETE_UNINSTALL_KEY
  ${If} $UseHklm == 1
    DeleteRegKey HKLM "$UninstallKey"
  ${Else}
    DeleteRegKey HKCU "$UninstallKey"
  ${EndIf}
!macroend
!macro READ_UNINSTALL_VAL NAME OUT
  ${If} $UseHklm == 1
    ReadRegStr ${OUT} HKLM "$UninstallKey" ${NAME}
  ${Else}
    ReadRegStr ${OUT} HKCU "$UninstallKey" ${NAME}
  ${EndIf}
!macroend
!macro READ_UNINSTALL_DWORD NAME OUT
  ${If} $UseHklm == 1
    ReadRegDWORD ${OUT} HKLM "$UninstallKey" ${NAME}
  ${Else}
    ReadRegDWORD ${OUT} HKCU "$UninstallKey" ${NAME}
  ${EndIf}
!macroend

; ---------------------------------------------------------------------------
; Variables (installer and uninstaller have separate storage for the same names)
; ---------------------------------------------------------------------------
Var InfoBeforeText
Var SilentArg
Var ModeExplicit
Var DirExplicit
Var DirParam
Var DirChosen
Var DirAutoValue
Var DirDefaultCU
Var DirDefaultAU
Var DirInvalid
Var NoFlArg
Var DoFlPath
Var MigrateOldEnabled
Var LaunchFlAfter
Var LogPath
Var LogBomDone
Var WaitPid
Var PidHandle
Var AutoUpdateFlow
Var WaitStartTick
Var WaitAnim
Var Sandbox
Var CurrentName
Var PrevName
Var SubKeyArg
Var PrevSubKeyArg
Var FlRegKeyArg
Var FlBaseKey
Var ElevatedChild
Var ExitCodeFile
Var FinalExitCode
Var IsElevated
Var UninstallKey
Var UninstallString
Var QuietString
Var UseHklm
Var PrevFound
Var PrevType
Var PrevLocation
Var PrevLocationNorm
Var PrevUninstaller
Var PrevMode
Var PrevVersion
Var PrevKeyHive
Var FlInstallPath
Var FlExe
Var FlDetected
Var FlRunning
Var FlPathDisplay
Var MigrateSubText
Var Dpi
Var InstallMode
Var InstallModeSel
Var InstallFailed
Var InstallErrText
Var FlResultText
Var OldResultText
Var P2ErrorText
Var StageText
Var CurPage
Var RailActive
Var RailUninst
Var BmpHandle
Var HPage
Var InfoEdit
Var DirEdit
Var P2Error
Var ModeSummary
Var P2BrowseOut
Var P2BrowseIn
Var P2BackOut
Var P2BackIn
Var P2Install
Var CkFlBox
Var CkFlIn
Var CkFlText
Var CkMigBox
Var CkMigIn
Var CkMigText
Var FlLed
Var FlLedText
Var FlPathText
Var FlRunWarn
Var CAFrame
Var CABar
Var CARadioOuter
Var CARadioDot
Var CBFrame
Var CBBar
Var CBRadioOuter
Var CBRadioDot
Var P1Next
Var P3Pct
Var P3Stage
Var P3Fill
Var P3Track
Var P3Tag1
Var P3Text1
Var P3Tag2
Var P3Text2
Var P3Tag3
Var P3Text3
Var P3Tag4
Var P3Text4
Var P3Err
Var P3Close
Var P3Started
Var P4Led
Var P4Title
Var P4Sub
Var P4ValDir
Var P4ValFl
Var P4ValOld
Var P4ValData
Var P4CkBox
Var P4CkIn
Var P4CkText
Var P4OpenOut
Var P4OpenIn
Var P4Finish
Var WaitFill
Var WaitTrack
Var WaitCancelOut
Var WaitCancelIn
Var FntTitle
Var FntCard
Var FntBody
Var FntSmall
Var FntPct
Var FntBtn
Var FntTick
Var FlMaxIdx
Var FlExactIdx
Var FlFreeIdx
Var FlExactCustom
Var FlExactPlug
Var FlExactSel
Var FlEnumIdx
Var FlSlot
Var FlListKey
Var FlSlotKey
Var FlTargetPath
Var FlMode
Var FlOrigPlug
Var FlOrigSel
Var FlCountChanged
Var FlOrigCount
Var FlNewCount
Var FlOrigCountMissing
Var OldFlMode
Var OldFlSubkey
Var OldFlPath
Var OldFlOrigPlug
Var OldFlOrigSel
Var OldFlCountChanged
Var OldFlOrigCount
Var OldFlNewCount
Var OldFlOrigCountMissing
Var FlFinalMode
Var FlFinalSlot
Var FlFinalPath
Var FlFinalOrigPlug
Var FlFinalOrigSel
Var FlFinalCountChanged
Var FlFinalOrigCount
Var FlFinalNewCount
Var FlFinalOrigCountMissing
Var FlCarry
Var CandIdx
Var CandKey
Var CandHive
Var CandType
Var CandMode
Var BestFound
Var BestRank
Var BestLoc
Var BestUn
Var BestVer
Var BestType
Var BestMode
Var BestHive
Var U1Title
Var U1Sub
Var U1Dir
Var U1Note
Var U1Confirm
Var U1CancelOut
Var U1CancelIn
Var U2StageText
Var U2Fill
Var U2Pct
Var U3Title
Var U3Sub
Var U3Finish
Var DirUserEdited
Var CandFoundLoc
Var CandFoundUn
Var CandFoundVer
Var CandFoundType
Var CandFoundMode
Var CandFoundLocNorm
Var P1CancelOut
Var P1CancelIn
Var U2Stage
Var CandRank
Var CurNorm
Var FlEnumName
Var InnoGone
Var OldRc
Var PrevUnArgs
Var PrevUnModeFlag
Var PrevUnResolved
Var ProbeLoc
Var SavedInstdir


; ---------------------------------------------------------------------------
; UI macros
; ---------------------------------------------------------------------------
!macro DipCreate style exstyle x y w h text out
  IntOp $R9 ${x} * $Dpi
  IntOp $R9 $R9 / 96
  IntOp $R8 ${y} * $Dpi
  IntOp $R8 $R8 / 96
  IntOp $R7 ${w} * $Dpi
  IntOp $R7 $R7 / 96
  IntOp $R6 ${h} * $Dpi
  IntOp $R6 $R6 / 96
  nsDialogs::CreateControl STATIC ${style} ${exstyle} $R9 $R8 $R7 $R6 "${text}"
  Pop ${out}
!macroend

!macro DipCreateClass class style exstyle x y w h text out
  IntOp $R9 ${x} * $Dpi
  IntOp $R9 $R9 / 96
  IntOp $R8 ${y} * $Dpi
  IntOp $R8 $R8 / 96
  IntOp $R7 ${w} * $Dpi
  IntOp $R7 $R7 / 96
  IntOp $R6 ${h} * $Dpi
  IntOp $R6 $R6 / 96
  nsDialogs::CreateControl ${class} ${style} ${exstyle} $R9 $R8 $R7 $R6 "${text}"
  Pop ${out}
!macroend

!macro MKTEXT x y w h style text out font fg bg
  !insertmacro DipCreate ${style} ${EX_NONE} ${x} ${y} ${w} ${h} "${text}" ${out}
  SetCtlColors ${out} ${fg} ${bg}
  SendMessage ${out} ${WM_SETFONT} ${font} 1
!macroend

!macro MKPRIBTN x y w h text out font
  !insertmacro DipCreate ${STY_LC} ${EX_NONE} ${x} ${y} ${w} ${h} "${text}" ${out}
  SetCtlColors ${out} ${C_WHITE} ${C_ACCENT}
  SendMessage ${out} ${WM_SETFONT} ${font} 1
!macroend

; two-layer secondary button: frame rect (x,y,w,h), inner label at +1/+1/-2/-2
!macro MKSECBTN x y w h text outFrame outInner font
  IntOp $R0 ${x} * $Dpi
  IntOp $R0 $R0 / 96
  IntOp $R1 ${y} * $Dpi
  IntOp $R1 $R1 / 96
  IntOp $R2 ${w} * $Dpi
  IntOp $R2 $R2 / 96
  IntOp $R3 ${h} * $Dpi
  IntOp $R3 $R3 / 96
  nsDialogs::CreateControl STATIC ${STY_LC} ${EX_NONE} $R0 $R1 $R2 $R3 ""
  Pop ${outFrame}
  SetCtlColors ${outFrame} ${C_STRONG} ${C_STRONG}
  IntOp $R4 1 * $Dpi
  IntOp $R4 $R4 / 96
  IntOp $R0 $R0 + $R4
  IntOp $R1 $R1 + $R4
  IntOp $R2 $R2 - $R4
  IntOp $R2 $R2 - $R4
  IntOp $R3 $R3 - $R4
  IntOp $R3 $R3 - $R4
  nsDialogs::CreateControl STATIC ${STY_LC} ${EX_NONE} $R0 $R1 $R2 $R3 "${text}"
  Pop ${outInner}
  SetCtlColors ${outInner} ${C_TEXT} ${C_CARD}
  SendMessage ${outInner} ${WM_SETFONT} ${font} 1
!macroend

; self-drawn checkbox: 17x17 box at (x,y), vertically centered text label at (x+26, y, w, 17)
!macro MKCHECK x y text w outBox outInner outText font
  IntOp $R0 ${x} * $Dpi
  IntOp $R0 $R0 / 96
  IntOp $R1 ${y} * $Dpi
  IntOp $R1 $R1 / 96
  IntOp $R2 17 * $Dpi
  IntOp $R2 $R2 / 96
  nsDialogs::CreateControl STATIC ${STY_LC} ${EX_NONE} $R0 $R1 $R2 $R2 ""
  Pop ${outBox}
  SetCtlColors ${outBox} ${C_STRONG} ${C_STRONG}
  IntOp $R3 1 * $Dpi
  IntOp $R3 $R3 / 96
  IntOp $R4 $R0 + $R3
  IntOp $R5 $R1 + $R3
  IntOp $R6 $R2 - $R3
  IntOp $R6 $R6 - $R3
  IntOp $R7 1 * $Dpi
  IntOp $R7 $R7 / 96
  IntOp $R5 $R5 + $R7
  IntOp $R6 $R6 - $R7
  nsDialogs::CreateControl STATIC ${STY_LC} ${EX_NONE} $R4 $R5 $R6 $R6 ""
  Pop ${outInner}
  SetCtlColors ${outInner} ${C_WHITE} ${C_GROOVE}
  SendMessage ${outInner} ${WM_SETFONT} $FntTick 1
  IntOp $R7 26 * $Dpi
  IntOp $R7 $R7 / 96
  IntOp $R4 $R0 + $R7
  IntOp $R7 ${w} * $Dpi
  IntOp $R7 $R7 / 96
  nsDialogs::CreateControl STATIC ${STY_LME} ${EX_NONE} $R4 $R1 $R7 $R2 "${text}"
  Pop ${outText}
  SetCtlColors ${outText} ${C_TEXT} ${C_CARD}
  SendMessage ${outText} ${WM_SETFONT} ${font} 1
!macroend

!macro HideOuter pageHwnd
  System::Call 'user32::GetWindow(p $HWNDPARENT, i 5) p .r0'
  ${Do}
    ${If} $0 == 0
      ${ExitDo}
    ${EndIf}
    ${If} $0 != ${pageHwnd}
      System::Call 'user32::ShowWindow(p $0, i 0)'
    ${EndIf}
    System::Call 'user32::GetWindow(p $0, i 2) p .r0'
  ${Loop}
!macroend

!macro FillClient pageHwnd
  System::Call '*(i 0, i 0, i 0, i 0) p .r0'
  System::Call 'user32::GetClientRect(p $HWNDPARENT, p $0)'
  System::Call '*$0(i, i, i .r2, i .r3)'
  System::Free $0
  System::Call 'user32::MoveWindow(p ${pageHwnd}, i 0, i 0, i $2, i $3, i 1)'
  !insertmacro HideOuter ${pageHwnd}
!macroend

!macro MKFOOTER note
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 0 506 900 54 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_RAIL}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 0 506 900 1 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro MKTEXT 20 522 560 16 ${STY_LM} "${note}" $0 $FntSmall ${C_DIM} ${C_RAIL}
!macroend

!macro MKKICK kick
  !insertmacro MKTEXT 204 20 460 16 ${STY_LM} "${kick}" $0 $FntSmall ${C_DIM} ${C_BG}
  !insertmacro MKTEXT 600 20 276 16 ${STY_LCR} "VST3 // v${T_APP_VERSION}" $0 $FntSmall ${C_DIM} ${C_BG}
!macroend

!macro RAILSTEP idx y num txt fn
  ${If} $RailActive == ${idx}
    !insertmacro DipCreate ${STY_L} ${EX_NONE} 0 ${y} 180 38 "" $0
    SetCtlColors $0 ${C_TEXT} ${C_ACTIVE}
    !insertmacro DipCreate ${STY_L} ${EX_NONE} 0 ${y} 2 38 "" $0
    SetCtlColors $0 ${C_ACCENT} ${C_ACCENT}
    !insertmacro MKTEXT 16 ${y} 26 38 ${STY_LC} "${num}" $0 $FntSmall ${C_ACCENT} ${C_ACTIVE}
    !insertmacro MKTEXT 44 ${y} 128 38 ${STY_LM} "${txt}" $0 $FntBody ${C_TEXT} ${C_ACTIVE}
    ${NSD_OnClick} $0 ${fn}
  ${Else}
    !insertmacro DipCreate ${STY_L} ${EX_NONE} 0 ${y} 180 38 "" $0
    SetCtlColors $0 ${C_TEXT} ${C_RAIL}
    !insertmacro MKTEXT 16 ${y} 26 38 ${STY_LC} "${num}" $0 $FntSmall ${C_DIM} ${C_RAIL}
    !insertmacro MKTEXT 44 ${y} 128 38 ${STY_LM} "${txt}" $0 $FntBody ${C_SUB} ${C_RAIL}
    ${NSD_OnClick} $0 ${fn}
  ${EndIf}
!macroend

!macro GEN_BUILDRAIL P
Function ${P}BuildRail
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 0 0 180 506 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_RAIL}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 179 0 1 506 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_BMP} ${EX_NONE} 38 20 104 104 "" $0
  ${NSD_SetStretchedBitmap} $0 "$PLUGINSDIR\rail-vinyl.bmp" $BmpHandle
  !insertmacro MKTEXT 38 132 104 14 ${STY_LC} "NETMUSIC.VST3" $0 $FntSmall ${C_SUB} ${C_RAIL}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 16 440 148 1 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro MKTEXT 16 448 148 14 ${STY_LM} "FLAC / MP3 ORIGINAL" $0 $FntSmall ${C_DIM} ${C_RAIL}
  !insertmacro MKTEXT 16 464 148 14 ${STY_LM} "BUNDLE INCLUDED" $0 $FntSmall ${C_DIM} ${C_RAIL}
  !insertmacro MKTEXT 16 480 148 14 ${STY_LM} "v${T_APP_VERSION}" $0 $FntSmall ${C_DIM} ${C_RAIL}
  ${If} $RailUninst == 1
    !insertmacro RAILSTEP 1 170 "01" "确认卸载" "${P}OnRail1"
    !insertmacro RAILSTEP 2 208 "02" "正在移除" "${P}OnRail2"
    !insertmacro RAILSTEP 3 246 "03" "卸载完成" "${P}OnRail3"
  ${Else}
    !insertmacro RAILSTEP 1 170 "01" "安装方式" "${P}OnRail1"
    !insertmacro RAILSTEP 2 208 "02" "目录与扫描" "${P}OnRail2"
    !insertmacro RAILSTEP 3 246 "03" "正在写入" "${P}OnRail3"
    !insertmacro RAILSTEP 4 284 "04" "安装完成" "${P}OnRail4"
  ${EndIf}
FunctionEnd
!macroend

!macro GEN_FIXOUTER P
Function ${P}FixOuterWindow
  IntOp $1 900 * $Dpi
  IntOp $1 $1 / 96
  IntOp $2 560 * $Dpi
  IntOp $2 $2 / 96
  System::Call 'user32::GetWindowLong(p $HWNDPARENT, i -16) i .r0'
  IntOp $3 $0 & 0xFFF8FFFF
  System::Call 'user32::SetWindowLong(p $HWNDPARENT, i -16, i $3) i .r0'
  System::Call 'user32::GetWindowLong(p $HWNDPARENT, i -20) i .r0'
  System::Call '*(i 0, i 0, i $1, i $2) p .r4'
  System::Call 'user32::AdjustWindowRectEx(p $4, i $3, i 0, i $0) i .r5'
  System::Call '*$4(i .r6, i .r7, i .r8, i .r9)'
  System::Free $4
  IntOp $6 $8 - $6
  IntOp $7 $9 - $7
  System::Call 'user32::GetSystemMetrics(i 0) i .r0'
  System::Call 'user32::GetSystemMetrics(i 1) i .r1'
  IntOp $8 $0 - $6
  IntOp $8 $8 / 2
  IntOp $9 $1 - $7
  IntOp $9 $9 / 2
  System::Call 'user32::SetWindowPos(p $HWNDPARENT, p 0, i $8, i $9, i $6, i $7, i 0x0024)'
FunctionEnd
!macroend

!macro GEN_FIXZORDER P
Function ${P}FixZOrder
  ; nsDialogs CreateControl stacks later siblings below earlier ones; walk GW_CHILD..GW_HWNDNEXT
  ; (current top -> bottom order before fix = creation order) and raise each to HWND_TOP so
  ; creation order becomes bottom -> top on screen.
  System::Call 'user32::GetWindow(p $HPage, i 5) p .r0'
  ${Do}
    ${If} $0 == 0
      ${ExitDo}
    ${EndIf}
    System::Call 'user32::GetWindow(p $0, i 2) p .r1'
    System::Call 'user32::SetWindowPos(p $0, p 0, i 0, i 0, i 0, i 0, i 0x0013) i .r2'
    StrCpy $0 $1
  ${Loop}
FunctionEnd
!macroend

!macro GEN_MKFONTS P
Function ${P}MakeFonts
  ; GDI CreateFontW takes exact negative pixel em-height (no point-size *4/3 rescale)
  ; and CLEARTYPE_QUALITY (5) with Microsoft YaHei UI (no embedded bitmap strikes).
  IntOp $R0 22 * $Dpi
  IntOp $R0 $R0 / 96
  IntOp $R0 $R0 * -1
  System::Call 'gdi32::CreateFontW(i $R0, i 0, i 0, i 0, i 700, i 0, i 0, i 0, i 1, i 0, i 0, i 5, i 0, w "Microsoft YaHei UI") p .r0'
  StrCpy $FntTitle $0
  IntOp $R0 15 * $Dpi
  IntOp $R0 $R0 / 96
  IntOp $R0 $R0 * -1
  System::Call 'gdi32::CreateFontW(i $R0, i 0, i 0, i 0, i 700, i 0, i 0, i 0, i 1, i 0, i 0, i 5, i 0, w "Microsoft YaHei UI") p .r0'
  StrCpy $FntCard $0
  IntOp $R0 13 * $Dpi
  IntOp $R0 $R0 / 96
  IntOp $R0 $R0 * -1
  System::Call 'gdi32::CreateFontW(i $R0, i 0, i 0, i 0, i 700, i 0, i 0, i 0, i 1, i 0, i 0, i 5, i 0, w "Microsoft YaHei UI") p .r0'
  StrCpy $FntBtn $0
  System::Call 'gdi32::CreateFontW(i $R0, i 0, i 0, i 0, i 400, i 0, i 0, i 0, i 1, i 0, i 0, i 5, i 0, w "Microsoft YaHei UI") p .r0'
  StrCpy $FntBody $0
  IntOp $R0 12 * $Dpi
  IntOp $R0 $R0 / 96
  IntOp $R0 $R0 * -1
  System::Call 'gdi32::CreateFontW(i $R0, i 0, i 0, i 0, i 400, i 0, i 0, i 0, i 1, i 0, i 0, i 5, i 0, w "Microsoft YaHei UI") p .r0'
  StrCpy $FntSmall $0
  IntOp $R0 40 * $Dpi
  IntOp $R0 $R0 / 96
  IntOp $R0 $R0 * -1
  System::Call 'gdi32::CreateFontW(i $R0, i 0, i 0, i 0, i 700, i 0, i 0, i 0, i 1, i 0, i 0, i 5, i 0, w "Microsoft YaHei UI") p .r0'
  StrCpy $FntPct $0
  IntOp $R0 14 * $Dpi
  IntOp $R0 $R0 / 96
  IntOp $R0 $R0 * -1
  System::Call 'gdi32::CreateFontW(i $R0, i 0, i 0, i 0, i 700, i 0, i 0, i 0, i 1, i 0, i 0, i 5, i 0, w "Microsoft YaHei UI") p .r0'
  StrCpy $FntTick $0
FunctionEnd
!macroend

!macro GEN_GUIINIT P
Function ${P}InitGuiCommon
  StrCpy $Dpi 96
  System::Call 'user32::GetDpiForWindow(p $HWNDPARENT) i .r0'
  ${If} $0 > 0
    StrCpy $Dpi $0
  ${EndIf}
  System::Call 'dwmapi::DwmSetWindowAttribute(p $HWNDPARENT, i 20, *i 1, i 4) i .r0'
  ${If} $0 != 0
    System::Call 'dwmapi::DwmSetWindowAttribute(p $HWNDPARENT, i 19, *i 1, i 4) i .r0'
  ${EndIf}
  System::Call 'dwmapi::DwmSetWindowAttribute(p $HWNDPARENT, i 35, *i 0x00121212, i 4) i .r0'
  System::Call 'dwmapi::DwmSetWindowAttribute(p $HWNDPARENT, i 36, *i 0x00EFEFEF, i 4) i .r0'
  Call ${P}FixOuterWindow
  Call ${P}MakeFonts
FunctionEnd
!macroend

; ---------------------------------------------------------------------------
; Shared helpers generated for installer (prefix "") and uninstaller ("un.")
; ---------------------------------------------------------------------------
!macro GEN_HELPERS P

Function ${P}GetParams
  ; output $R0 = parameter string (command line without the executable path)
  StrCpy $R0 $CMDLINE
  StrCpy $R2 $R0 1
  ${If} $R2 == '"'
    StrCpy $R3 1
    ${Do}
      StrCpy $R2 $R0 1 $R3
      ${If} $R2 == ""
        ${ExitDo}
      ${EndIf}
      ${If} $R2 == '"'
        IntOp $R3 $R3 + 1
        ${ExitDo}
      ${EndIf}
      IntOp $R3 $R3 + 1
    ${Loop}
    StrCpy $R0 $R0 "" $R3
  ${Else}
    StrCpy $R3 0
    ${Do}
      StrCpy $R2 $R0 1 $R3
      ${If} $R2 == ""
        ${ExitDo}
      ${EndIf}
      ${If} $R2 == " "
        IntOp $R3 $R3 + 1
        ${ExitDo}
      ${EndIf}
      IntOp $R3 $R3 + 1
    ${Loop}
    StrCpy $R0 $R0 "" $R3
  ${EndIf}
FunctionEnd

Function ${P}NextToken
  ; input $R0 = remaining; output $R1 = token (outer quotes stripped), $R0 = remaining
  StrCpy $R1 ""
  StrCpy $R2 0
  ${Do}
    StrCpy $R3 $R0 1
    ${If} $R3 != " "
      ${ExitDo}
    ${EndIf}
    StrCpy $R0 $R0 "" 1
  ${Loop}
  ${If} $R0 == ""
    Return
  ${EndIf}
  ${Do}
    StrCpy $R3 $R0 1
    ${If} $R3 == ""
      ${ExitDo}
    ${EndIf}
    ${If} $R3 == " "
    ${AndIf} $R2 == 0
      ${ExitDo}
    ${EndIf}
    ${If} $R3 == '"'
      ${If} $R2 == 0
        StrCpy $R2 1
      ${Else}
        StrCpy $R2 0
      ${EndIf}
      StrCpy $R0 $R0 "" 1
    ${Else}
      StrCpy $R1 $R1$R3
      StrCpy $R0 $R0 "" 1
    ${EndIf}
  ${Loop}
  ${Do}
    StrCpy $R3 $R0 1
    ${If} $R3 != " "
      ${ExitDo}
    ${EndIf}
    StrCpy $R0 $R0 "" 1
  ${Loop}
FunctionEnd

Function ${P}SplitEq
  ; input $R1; output $R2 = key, $R3 = value, $R4 = 1 if '=' found
  StrCpy $R2 ""
  StrCpy $R3 ""
  StrCpy $R4 0
  StrCpy $R5 0
  ${Do}
    StrCpy $R6 $R1 1 $R5
    ${If} $R6 == ""
      ${ExitDo}
    ${EndIf}
    ${If} $R6 == "="
    ${AndIf} $R4 == 0
      StrCpy $R4 1
      IntOp $R5 $R5 + 1
      ${Continue}
    ${EndIf}
    ${If} $R4 == 0
      StrCpy $R2 $R2$R6
    ${Else}
      StrCpy $R3 $R3$R6
    ${EndIf}
    IntOp $R5 $R5 + 1
  ${Loop}
FunctionEnd

Function ${P}ParseCmdLine
  StrCpy $SilentArg 0
  StrCpy $ModeExplicit 0
  StrCpy $DirExplicit 0
  StrCpy $DirParam ""
  StrCpy $NoFlArg 0
  StrCpy $LogPath ""
  StrCpy $WaitPid ""
  StrCpy $SubKeyArg ""
  StrCpy $PrevSubKeyArg ""
  StrCpy $FlRegKeyArg ""
  StrCpy $ElevatedChild 0
  StrCpy $ExitCodeFile ""
  StrCpy $Sandbox 0
  Call ${P}GetParams
  ${Do}
    Call ${P}NextToken
    ${If} $R1 == ""
      ${ExitDo}
    ${EndIf}
    StrCpy $R2 $R1 3
    ${If} $R2 == "/D="
      StrCpy $R3 $R1 "" 3
      ${If} $R0 != ""
        StrCpy $R3 "$R3 $R0"
      ${EndIf}
      StrCpy $DirParam $R3
      StrCpy $DirExplicit 1
      StrCpy $R0 ""
      ${ExitDo}
    ${EndIf}
    Call ${P}SplitEq
    ${If} $R4 == 0
      ${If} $R1 == "/S"
      ${OrIf} $R1 == "/SILENT"
      ${OrIf} $R1 == "/VERYSILENT"
        StrCpy $SilentArg 1
      ${ElseIf} $R1 == "/CURRENTUSER"
        StrCpy $ModeExplicit 1
      ${ElseIf} $R1 == "/ALLUSERS"
        StrCpy $ModeExplicit 2
      ${ElseIf} $R1 == "/NOFLPATH"
        StrCpy $NoFlArg 1
      ${ElseIf} $R1 == "/ELEVATEDCHILD"
        StrCpy $ElevatedChild 1
      ${EndIf}
    ${Else}
      ${If} $R2 == "/DIR"
        StrCpy $DirParam $R3
        StrCpy $DirExplicit 1
      ${ElseIf} $R2 == "/NOFLPATH"
        StrCpy $NoFlArg 1
      ${ElseIf} $R2 == "/LOG"
        StrCpy $LogPath $R3
      ${ElseIf} $R2 == "/WAIT_PID"
        StrCpy $WaitPid $R3
      ${ElseIf} $R2 == "/UNINSTALLSUBKEY"
        StrCpy $SubKeyArg $R3
        StrCpy $Sandbox 1
      ${ElseIf} $R2 == "/PREVSUBKEY"
        StrCpy $PrevSubKeyArg $R3
        StrCpy $Sandbox 1
      ${ElseIf} $R2 == "/FLREGKEY"
        StrCpy $FlRegKeyArg $R3
      ${ElseIf} $R2 == "/EXITCODEFILE"
        StrCpy $ExitCodeFile $R3
      ${EndIf}
    ${EndIf}
  ${Loop}
FunctionEnd

Function ${P}ValidateParams
  ; uninstall key names
  StrCpy $CurrentName "${T_APP_ID}"
  ${If} $SubKeyArg != ""
    StrCpy $R0 $SubKeyArg
    Call ${P}ValidateSubKey
    ${If} $R2 != 1
      SetErrorLevel 87
      Quit
    ${EndIf}
    StrCpy $CurrentName $SubKeyArg
  ${EndIf}
  StrCpy $PrevName $CurrentName
  ${If} $PrevSubKeyArg != ""
    StrCpy $R0 $PrevSubKeyArg
    Call ${P}ValidateSubKey
    ${If} $R2 != 1
      SetErrorLevel 87
      Quit
    ${EndIf}
    StrCpy $PrevName $PrevSubKeyArg
  ${EndIf}
  ; FL registry root override
  StrCpy $FlBaseKey "${FL_DEFAULT_KEY}"
  ${If} $FlRegKeyArg != ""
    StrCpy $R0 $FlRegKeyArg
    Call ${P}ValidateFlRegKey
    ${If} $R2 != 1
      SetErrorLevel 87
      Quit
    ${EndIf}
    StrCpy $FlBaseKey $FlRegKeyArg
  ${EndIf}
  ; WAIT_PID must be numeric
  ${If} $WaitPid != ""
    StrCpy $R0 $WaitPid
    Call ${P}IsNumeric
    ${If} $R2 != 1
      StrCpy $WaitPid ""
    ${EndIf}
  ${EndIf}
  ; /SILENT and /VERYSILENT map to native silent
  ${If} $SilentArg == 1
    SetSilent silent
  ${EndIf}
FunctionEnd

Function ${P}StrContains
  ; $R0 haystack, $R1 needle -> $R2 = 1/0 (case-insensitive)
  StrCpy $R2 0
  StrLen $R5 $R0
  StrLen $R6 $R1
  ${If} $R6 == 0
    StrCpy $R2 1
    Return
  ${EndIf}
  ${If} $R6 > $R5
    Return
  ${EndIf}
  StrCpy $R4 0
  ${Do}
    StrCpy $R7 $R0 $R6 $R4
    ${If} $R7 == $R1
      StrCpy $R2 1
      Return
    ${EndIf}
    IntOp $R4 $R4 + 1
    IntOp $R8 $R4 + $R6
    ${If} $R8 > $R5
      ${ExitDo}
    ${EndIf}
  ${Loop}
FunctionEnd

Function ${P}ValidateSubKey
  ; $R0 name -> $R2 = 1 valid / 0 invalid
  StrCpy $R2 0
  StrLen $R3 $R0
  ${If} $R3 < 1
    Return
  ${EndIf}
  ${If} $R3 > 128
    Return
  ${EndIf}
  ${If} $R0 == "."
  ${OrIf} $R0 == ".."
    Return
  ${EndIf}
  StrCpy $R4 0
  ${Do}
    StrCpy $R5 $R0 1 $R4
    ${If} $R5 == ""
      ${ExitDo}
    ${EndIf}
    StrCpy $R6 "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-"
    StrCpy $R7 0
    StrCpy $R8 0
    ${Do}
      StrCpy $R9 $R6 1 $R7
      ${If} $R9 == ""
        ${ExitDo}
      ${EndIf}
      ${If} $R9 == $R5
        StrCpy $R8 1
        ${ExitDo}
      ${EndIf}
      IntOp $R7 $R7 + 1
    ${Loop}
    ${If} $R8 == 0
      Return
    ${EndIf}
    IntOp $R4 $R4 + 1
  ${Loop}
  StrCpy $R2 1
FunctionEnd

Function ${P}ValidateFlRegKey
  ; $R0 path -> $R2 = 1 valid / 0 invalid
  StrCpy $R2 0
  ${If} $R0 == ""
    Return
  ${EndIf}
  StrCpy $R3 $R0 1
  ${If} $R3 == "\"
    Return
  ${EndIf}
  StrCpy $R3 $R0 9
  ${If} $R3 != "SOFTWARE\"
    Return
  ${EndIf}
  StrCpy $R1 "HKEY"
  Call ${P}StrContains
  ${If} $R2 == 1
    StrCpy $R2 0
    Return
  ${EndIf}
  StrCpy $R1 ".."
  Call ${P}StrContains
  ${If} $R2 == 1
    StrCpy $R2 0
    Return
  ${EndIf}
  StrCpy $R2 1
FunctionEnd

Function ${P}IsNumeric
  ; $R0 -> $R2 = 1/0, $R3 = integer value
  StrCpy $R2 0
  StrCpy $R3 0
  StrLen $R4 $R0
  ${If} $R4 < 1
    Return
  ${EndIf}
  ${If} $R4 > 6
    Return
  ${EndIf}
  StrCpy $R5 0
  ${Do}
    StrCpy $R6 $R0 1 $R5
    ${If} $R6 == ""
      ${ExitDo}
    ${EndIf}
    StrCpy $R7 "0123456789"
    StrCpy $R8 0
    ${Do}
      StrCpy $R9 $R7 1 $R8
      ${If} $R9 == ""
        Return
      ${EndIf}
      ${If} $R9 == $R6
        ${ExitDo}
      ${EndIf}
      IntOp $R8 $R8 + 1
    ${Loop}
    IntOp $R3 $R3 * 10
    IntOp $R3 $R3 + $R8
    IntOp $R5 $R5 + 1
  ${Loop}
  StrCpy $R2 1
FunctionEnd

Function ${P}TrimSpaces
  ; $R0 -> $R2 trimmed
  StrCpy $R2 $R0
  ${Do}
    StrCpy $R3 $R2 1
    ${If} $R3 != " "
      ${ExitDo}
    ${EndIf}
    StrCpy $R2 $R2 "" 1
    ${If} $R2 == ""
      ${ExitDo}
    ${EndIf}
  ${Loop}
  ${Do}
    StrLen $R1 $R2
    ${If} $R1 == 0
      ${ExitDo}
    ${EndIf}
    IntOp $R4 $R1 - 1
    StrCpy $R3 $R2 1 $R4
    ${If} $R3 != " "
      ${ExitDo}
    ${EndIf}
    StrCpy $R2 $R2 $R4
  ${Loop}
FunctionEnd

Function ${P}NormalizeDir
  ; $R0 -> $R2 (trim spaces, strip trailing backslashes except drive root)
  Call ${P}TrimSpaces
  ${Do}
    StrLen $R1 $R2
    ${If} $R1 <= 3
      ${ExitDo}
    ${EndIf}
    IntOp $R4 $R1 - 1
    StrCpy $R3 $R2 1 $R4
    ${If} $R3 != "\"
      ${ExitDo}
    ${EndIf}
    StrCpy $R2 $R2 $R4
  ${Loop}
FunctionEnd

Function ${P}EnsureTrailSlash
  ; $R0 -> $R0 with trailing backslash when non-empty
  StrCpy $R2 $R0
  StrLen $R1 $R2
  ${If} $R1 == 0
    Return
  ${EndIf}
  IntOp $R3 $R1 - 1
  StrCpy $R4 $R2 1 $R3
  ${If} $R4 != "\"
    StrCpy $R0 "$R2\"
  ${EndIf}
FunctionEnd

Function ${P}LogLine
  ; input $0 = text; appends UTF-16LE with BOM at first write
  ${If} $LogPath == ""
    Return
  ${EndIf}
  StrLen $2 $0
  IntOp $2 $2 * 2
  System::Call 'kernel32::CreateFileW(w "$LogPath", i 0x0004, i 7, p 0, i 4, i 0x80, p 0) p .r3'
  ${If} $3 == 0
    Return
  ${EndIf}
  ${If} $LogBomDone == 0
    StrCpy $LogBomDone 1
    System::Call '*(i 0x0000FEFF) p .r4'
    System::Call 'kernel32::WriteFile(p $3, p $4, i 2, *i .r5, p 0)'
    System::Free $4
  ${EndIf}
  System::Call 'kernel32::WriteFile(p $3, w r0, i $2, *i .r5, p 0)'
  System::Call '*(i 0x000A000D) p .r4'
  System::Call 'kernel32::WriteFile(p $3, p $4, i 4, *i .r5, p 0)'
  System::Free $4
  System::Call 'kernel32::CloseHandle(p $3)'
FunctionEnd

!macroend

!insertmacro GEN_HELPERS ""
!insertmacro GEN_FIXOUTER ""
!insertmacro GEN_FIXZORDER ""
!insertmacro GEN_MKFONTS ""
!insertmacro GEN_BUILDRAIL ""
!insertmacro GEN_GUIINIT ""

; ---------------------------------------------------------------------------
; Installer: init / detection
; ---------------------------------------------------------------------------
Function .onInit
  SetRegView 64
  StrCpy $InfoBeforeText "{{INFO_BEFORE_TEXT}}"
  Call ParseCmdLine
  Call ValidateParams
  UserInfo::GetAccountType
  Pop $0
  StrCpy $IsElevated 0
  ${If} $0 == "Admin"
    StrCpy $IsElevated 1
  ${EndIf}
  InitPluginsDir
  SetOutPath $PLUGINSDIR
  File "${T_ASSETS_DIR}\rail-vinyl.bmp"
  SetOutPath $TEMP
  StrCpy $DoFlPath 1
  ${If} $NoFlArg == 1
    StrCpy $DoFlPath 0
  ${EndIf}
  StrCpy $MigrateOldEnabled 1
  StrCpy $InstallFailed 0
  StrCpy $InstallErrText ""
  StrCpy $FinalExitCode 0
  StrCpy $P3Started 0
  StrCpy $LogBomDone 0
  StrCpy $AutoUpdateFlow 0
  StrCpy $PidHandle 0
  StrCpy $FlMode 0
  StrCpy $FlResultText ""
  StrCpy $OldResultText ""
  StrCpy $CurPage 0
  StrCpy $RailUninst 0
  StrCpy $DirUserEdited 0
  StrCpy $DirInvalid 0
  StrCpy $P2ErrorText ""
  GetKnownFolderPath $0 {F1B32785-6FBA-4FCF-9D55-7B8E7F157091}
  ${If} $0 == ""
    StrCpy $0 $LOCALAPPDATA
  ${EndIf}
  StrCpy $DirDefaultCU "$0\Programs\Common\VST3\Netmusic"
  StrCpy $DirDefaultAU "$COMMONFILES64\VST3\Netmusic"
  Call DetectFl
  Call DetectPrev
  ${If} $ModeExplicit == 1
    StrCpy $InstallMode 0
  ${ElseIf} $ModeExplicit == 2
    StrCpy $InstallMode 1
  ${ElseIf} $PrevFound == 1
    StrCpy $InstallMode $PrevMode
  ${Else}
    StrCpy $InstallMode 0
  ${EndIf}
  StrCpy $InstallModeSel $InstallMode
  ${If} $DirExplicit == 1
    StrCpy $DirChosen $DirParam
  ${ElseIf} $PrevFound == 1
    ${If} $PrevLocation != ""
      StrCpy $DirChosen $PrevLocation
    ${Else}
      Call DirDefaultForMode
      StrCpy $DirChosen $R2
    ${EndIf}
  ${Else}
    Call DirDefaultForMode
    StrCpy $DirChosen $R2
  ${EndIf}
  StrCpy $R0 $DirChosen
  Call NormalizeDir
  StrCpy $DirChosen $R2
  ${If} $DirExplicit == 1
    StrCpy $DirParam $DirChosen
  ${EndIf}
  StrCpy $INSTDIR $DirChosen
  StrCpy $R0 $DirChosen
  Call IsDriveRoot
  ${If} $R2 == 1
    ${If} ${Silent}
      SetErrorLevel 87
      Quit
    ${Else}
      StrCpy $DirInvalid 1
    ${EndIf}
  ${EndIf}
  ${If} $WaitPid != ""
    StrCpy $AutoUpdateFlow 1
    System::Call 'kernel32::OpenProcess(i 0x101000, i 0, i $WaitPid) p .r0'
    StrCpy $PidHandle $0
    ${If} $PidHandle != 0
      System::Call 'kernel32::GetExitCodeProcess(p $PidHandle, *i .r1) i .r2'
      ${If} $1 != 259
        System::Call 'kernel32::CloseHandle(p $PidHandle)'
        StrCpy $PidHandle 0
      ${EndIf}
    ${EndIf}
  ${EndIf}
  ${If} ${Silent}
  ${AndIf} $InstallMode == 1
  ${AndIf} $IsElevated == 0
  ${AndIf} $ElevatedChild == 0
    Call ElevateSilentParent
  ${EndIf}
  StrCpy $0 "event=init mode=$InstallMode dir=$INSTDIR sandbox=$Sandbox dofl=$DoFlPath prev=$PrevFound waitpid=$WaitPid"
  Call LogLine
FunctionEnd

Function .onGUIInit
  Call InitGuiCommon
FunctionEnd

Function DirDefaultForMode
  ; -> $R2
  ${If} $InstallModeSel == 1
    StrCpy $R0 $DirDefaultAU
  ${Else}
    StrCpy $R0 $DirDefaultCU
  ${EndIf}
  Call NormalizeDir
FunctionEnd

Function ComputeAutoDir
  ; -> $DirAutoValue
  ${If} $DirExplicit == 1
    StrCpy $R0 $DirParam
    Call NormalizeDir
    StrCpy $DirAutoValue $R2
    Return
  ${EndIf}
  ${If} $PrevFound == 1
  ${AndIf} $PrevLocation != ""
    StrCpy $R0 $PrevLocation
    Call NormalizeDir
    StrCpy $DirAutoValue $R2
    Return
  ${EndIf}
  Call DirDefaultForMode
  StrCpy $DirAutoValue $R2
FunctionEnd

Function DetectFl
  StrCpy $FlDetected 0
  StrCpy $FlInstallPath ""
  StrCpy $FlExe ""
  ReadRegStr $FlInstallPath HKCU "SOFTWARE\Image-Line\Shared\Paths" "Install path"
  ReadRegStr $FlExe HKCU "SOFTWARE\Image-Line\Shared\Paths" "FL Studio"
  ${If} $FlExe == ""
  ${AndIf} $FlInstallPath != ""
    StrCpy $FlExe "$FlInstallPath\FL64.exe"
  ${EndIf}
  ${If} $FlExe != ""
    ${If} ${FileExists} "$FlExe"
      StrCpy $FlDetected 1
    ${EndIf}
  ${EndIf}
  ${If} $FlDetected == 0
  ${AndIf} $FlInstallPath != ""
    ${If} ${FileExists} "$FlInstallPath\FL64.exe"
      StrCpy $FlExe "$FlInstallPath\FL64.exe"
      StrCpy $FlDetected 1
    ${EndIf}
  ${EndIf}
  StrCpy $FlPathDisplay "未检测到 FL Studio 安装路径"
  ${If} $FlDetected == 1
    StrCpy $FlPathDisplay $FlExe
  ${ElseIf} $FlInstallPath != ""
    StrCpy $FlPathDisplay $FlInstallPath
  ${EndIf}
  StrLen $R0 $FlPathDisplay
  ${If} $R0 > 64
    StrCpy $FlPathDisplay $FlPathDisplay 61
    StrCpy $FlPathDisplay "$FlPathDisplay..."
  ${EndIf}
  StrCpy $FlRunning 0
  nsExec::ExecToStack 'tasklist /FI "IMAGENAME eq FL64.exe" /NH'
  Pop $0
  Pop $1
  ${If} $1 != ""
    StrCpy $R0 $1
    StrCpy $R1 "FL64.exe"
    Call StrContains
    ${If} $R2 == 1
      StrCpy $FlRunning 1
    ${EndIf}
  ${EndIf}
FunctionEnd

!macro PROBE_PREV ROOT DEFMODE
  StrCpy $R3 ""
  StrCpy $R5 ""
  StrCpy $R4 ""
  StrCpy $R9 ${DEFMODE}
  ReadRegStr $R3 ${ROOT} "$R1" "InstallLocation"
  ${If} $R3 != ""
    ReadRegStr $R5 ${ROOT} "$R1" "DisplayVersion"
    ReadRegStr $R4 ${ROOT} "$R1" "UninstallString"
    ClearErrors
    ReadRegDWORD $R9 ${ROOT} "$R1" "InstallMode"
    IfErrors 0 +2
      StrCpy $R9 ${DEFMODE}
  ${EndIf}
!macroend

Function ProbePrevKey
  ; in: $R0 hive (0 HKCU / 1 HKLM), $R1 key path, $R6 type (1 nsis / 2 inno), $R7 default mode
  ; out: $R2 found, $R3 location, $R4 uninstaller exe, $R5 version, $R8 type, $R9 mode
  StrCpy $R2 0
  StrCpy $R3 ""
  StrCpy $R4 ""
  StrCpy $R5 ""
  StrCpy $R8 $R6
  StrCpy $R9 $R7
  ${If} $R0 == 1
    !insertmacro PROBE_PREV HKLM $R7
  ${Else}
    !insertmacro PROBE_PREV HKCU $R7
  ${EndIf}
  ${If} $R3 == ""
    Return
  ${EndIf}
  StrCpy $ProbeLoc $R3
  StrCpy $R0 $R4
  Call ExtractQuotedExe
  StrCpy $R4 $R1
  StrCpy $R3 $ProbeLoc
  ${If} $R4 == ""
    ${If} $R8 == 2
      StrCpy $R4 "$R3\unins000.exe"
    ${Else}
      StrCpy $R4 "$R3\Uninstall.exe"
    ${EndIf}
  ${EndIf}
  StrCpy $R2 1
FunctionEnd

Function DetectPrev
  StrCpy $PrevFound 0
  StrCpy $PrevType 0
  StrCpy $PrevLocation ""
  StrCpy $PrevUninstaller ""
  StrCpy $PrevMode 0
  StrCpy $PrevVersion ""
  StrCpy $PrevKeyHive 0
  ${If} $Sandbox == 1
    StrCpy $R0 0
    StrCpy $R1 "${UNINSTALL_KEY_BASE}\$PrevName"
    StrCpy $R6 1
    StrCpy $R7 0
    Call ProbePrevKey
    ${If} $R2 == 1
      StrCpy $PrevFound 1
      StrCpy $PrevType $R8
      StrCpy $PrevLocation $R3
      StrCpy $PrevUninstaller $R4
      StrCpy $PrevVersion $R5
      StrCpy $PrevMode $R9
      StrCpy $PrevKeyHive 0
    ${EndIf}
  ${Else}
    StrCpy $BestFound 0
    StrCpy $BestRank -1
    StrCpy $CandIdx 0
    ${Do}
      ${If} $CandIdx == 0
        StrCpy $CandKey "${UNINSTALL_KEY_BASE}\${T_APP_ID}"
        StrCpy $CandHive 0
        StrCpy $CandType 1
        StrCpy $CandMode 0
      ${ElseIf} $CandIdx == 1
        StrCpy $CandKey "${UNINSTALL_KEY_BASE}\${T_APP_ID}"
        StrCpy $CandHive 1
        StrCpy $CandType 1
        StrCpy $CandMode 1
      ${ElseIf} $CandIdx == 2
        StrCpy $CandKey "${UNINSTALL_KEY_BASE}\${T_APP_ID}_is1"
        StrCpy $CandHive 0
        StrCpy $CandType 2
        StrCpy $CandMode 0
      ${ElseIf} $CandIdx == 3
        StrCpy $CandKey "${UNINSTALL_KEY_BASE}\${T_APP_ID}_is1"
        StrCpy $CandHive 1
        StrCpy $CandType 2
        StrCpy $CandMode 1
      ${Else}
        ${ExitDo}
      ${EndIf}
      StrCpy $R0 $CandHive
      StrCpy $R1 $CandKey
      StrCpy $R6 $CandType
      StrCpy $R7 $CandMode
      Call ProbePrevKey
      ${If} $R2 == 1
        StrCpy $CandFoundLoc $R3
        StrCpy $CandFoundUn $R4
        StrCpy $CandFoundVer $R5
        StrCpy $CandFoundType $R8
        StrCpy $CandFoundMode $R9
        StrCpy $CandRank 1
        ${If} $DirExplicit == 1
          StrCpy $R0 $CandFoundLoc
          Call NormalizeDir
          StrCpy $CandFoundLocNorm $R2
          StrCpy $R0 $DirParam
          Call NormalizeDir
          ${If} $CandFoundLocNorm == $R2
            IntOp $CandRank $CandRank + 4
          ${EndIf}
        ${EndIf}
        ${If} $ModeExplicit == 1
        ${AndIf} $CandFoundMode == 0
          IntOp $CandRank $CandRank + 2
        ${ElseIf} $ModeExplicit == 2
        ${AndIf} $CandFoundMode == 1
          IntOp $CandRank $CandRank + 2
        ${EndIf}
        ${If} $CandRank > $BestRank
          StrCpy $BestRank $CandRank
          StrCpy $BestFound 1
          StrCpy $BestLoc $CandFoundLoc
          StrCpy $BestUn $CandFoundUn
          StrCpy $BestVer $CandFoundVer
          StrCpy $BestType $CandFoundType
          StrCpy $BestMode $CandFoundMode
          StrCpy $BestHive $CandHive
        ${EndIf}
      ${EndIf}
      IntOp $CandIdx $CandIdx + 1
    ${Loop}
    ${If} $BestFound == 1
      StrCpy $PrevFound 1
      StrCpy $PrevLocation $BestLoc
      StrCpy $PrevUninstaller $BestUn
      StrCpy $PrevVersion $BestVer
      StrCpy $PrevType $BestType
      StrCpy $PrevMode $BestMode
      StrCpy $PrevKeyHive $BestHive
    ${EndIf}
  ${EndIf}
FunctionEnd

Function IsDriveRoot
  ; $R0 -> $R2 = 1 if empty / "C:" / "C:\"
  StrCpy $R2 0
  StrLen $R1 $R0
  ${If} $R1 == 0
    StrCpy $R2 1
    Return
  ${EndIf}
  ${If} $R1 == 2
    StrCpy $R3 $R0 1 1
    ${If} $R3 == ":"
      StrCpy $R2 1
    ${EndIf}
    Return
  ${EndIf}
  ${If} $R1 == 3
    StrCpy $R3 $R0 1 1
    StrCpy $R4 $R0 1 2
    ${If} $R3 == ":"
    ${AndIf} $R4 == "\"
      StrCpy $R2 1
    ${EndIf}
  ${EndIf}
FunctionEnd

Function ExtractQuotedExe
  ; $R0 -> $R1 = first token (quoted or up to first space)
  StrCpy $R1 ""
  StrCpy $R2 $R0 1
  ${If} $R2 == '"'
    StrCpy $R3 1
    ${Do}
      StrCpy $R2 $R0 1 $R3
      ${If} $R2 == ""
      ${OrIf} $R2 == '"'
        ${ExitDo}
      ${EndIf}
      StrCpy $R1 $R1$R2
      IntOp $R3 $R3 + 1
    ${Loop}
  ${Else}
    StrCpy $R3 0
    ${Do}
      StrCpy $R2 $R0 1 $R3
      ${If} $R2 == ""
      ${OrIf} $R2 == " "
        ${ExitDo}
      ${EndIf}
      StrCpy $R1 $R1$R2
      IntOp $R3 $R3 + 1
    ${Loop}
  ${EndIf}
FunctionEnd


; ---------------------------------------------------------------------------
; Installer: elevation, waiting, migration, registry, FL registration
; ---------------------------------------------------------------------------
Function ElevateSilentParent
  System::Call 'kernel32::GetTickCount() i .r0'
  StrCpy $R1 "$TEMP\netmusic-elev-$0.txt"
  Delete "$R1"
  StrCpy $R2 '/S /ALLUSERS /ELEVATEDCHILD /DIR="$INSTDIR" /EXITCODEFILE="$R1"'
  ${If} $NoFlArg == 1
  ${OrIf} $DoFlPath == 0
    StrCpy $R2 "$R2 /NOFLPATH=1"
  ${EndIf}
  ${If} $Sandbox == 1
    StrCpy $R2 "$R2 /UNINSTALLSUBKEY=$CurrentName /PREVSUBKEY=$PrevName /FLREGKEY=$FlBaseKey"
  ${EndIf}
  ${If} $LogPath != ""
    StrCpy $R2 '$R2 /LOG="$LogPath"'
  ${EndIf}
  ${If} $WaitPid != ""
    StrCpy $R2 "$R2 /WAIT_PID=$WaitPid"
  ${EndIf}
  StrCpy $0 $R2
  System::Call 'shell32::ShellExecuteW(p $HWNDPARENT, w "runas", w "$EXEPATH", w r0, p 0, i 1) p .r3'
  ${If} $3 <= 32
    SetErrorLevel 1223
    Quit
  ${EndIf}
  StrCpy $R4 0
  ${Do}
    Sleep 300
    ${If} ${FileExists} "$R1"
      FileOpen $9 "$R1" r
      FileRead $9 $R5
      FileClose $9
      ${If} $R5 != ""
        ${ExitDo}
      ${EndIf}
    ${EndIf}
    IntOp $R4 $R4 + 1
    ${If} $R4 > 2000
      SetErrorLevel 1460
      Quit
    ${EndIf}
  ${Loop}
  Delete "$R1"
  IntOp $R6 $R5 + 0
  SetErrorLevel $R6
  Quit
FunctionEnd

Function LaunchElevatedGui
  ; All-users install from the GUI re-launches the same installer elevated and silent;
  ; ElevateSilentParent waits for the elevated child and mirrors its exit code.
  Call ElevateSilentParent
FunctionEnd

Function WriteExitCodeFile
  ${If} $ExitCodeFile == ""
    Return
  ${EndIf}
  FileOpen $9 "$ExitCodeFile" w
  FileWrite $9 "$FinalExitCode"
  FileClose $9
FunctionEnd

Function FinishInstallFailed
  StrCpy $FinalExitCode 5
  ${If} $ElevatedChild == 1
    Call WriteExitCodeFile
  ${EndIf}
  StrCpy $0 "event=install-failed reason=$InstallErrText"
  Call LogLine
FunctionEnd

Function WaitForPidSilent
  StrCpy $R0 0
  ${Do}
    ${If} $PidHandle == 0
      ${ExitDo}
    ${EndIf}
    System::Call 'kernel32::GetExitCodeProcess(p $PidHandle, *i .r1) i .r2'
    ${If} $1 != 259
      System::Call 'kernel32::CloseHandle(p $PidHandle)'
      StrCpy $PidHandle 0
      ${ExitDo}
    ${EndIf}
    Sleep 500
    IntOp $R0 $R0 + 1
    ${If} $R0 >= 3600
      StrCpy $InstallFailed 1
      StrCpy $InstallErrText "等待宿主进程退出超时（30 分钟），已中止安装。"
      ${ExitDo}
    ${EndIf}
  ${Loop}
FunctionEnd

Function ResolvePrevUninstaller
  StrCpy $PrevUnResolved ""
  ${If} $PrevUninstaller != ""
    ${If} ${FileExists} "$PrevUninstaller"
      StrCpy $PrevUnResolved $PrevUninstaller
      Return
    ${EndIf}
  ${EndIf}
  ${If} $PrevLocationNorm != ""
    ${If} $PrevType == 2
      ${If} ${FileExists} "$PrevLocationNorm\unins000.exe"
        StrCpy $PrevUnResolved "$PrevLocationNorm\unins000.exe"
      ${EndIf}
    ${Else}
      ${If} ${FileExists} "$PrevLocationNorm\Uninstall.exe"
        StrCpy $PrevUnResolved "$PrevLocationNorm\Uninstall.exe"
      ${EndIf}
    ${EndIf}
  ${EndIf}
FunctionEnd

Function WaitInnoGone
  StrCpy $InnoGone 0
  StrCpy $R0 0
  ${Do}
    Sleep 500
    StrCpy $R1 1
    ${If} ${FileExists} "$PrevLocationNorm\unins000.exe"
      StrCpy $R1 0
    ${EndIf}
    ${If} ${FileExists} "$PrevLocationNorm\Netmusic.vst3\Contents\x86_64-win\Netmusic.vst3"
      StrCpy $R1 0
    ${EndIf}
    ${If} $PrevKeyHive == 1
      ReadRegStr $R2 HKLM "${UNINSTALL_KEY_BASE}\$PrevName" "InstallLocation"
    ${Else}
      ReadRegStr $R2 HKCU "${UNINSTALL_KEY_BASE}\$PrevName" "InstallLocation"
    ${EndIf}
    ${If} $R2 != ""
      StrCpy $R1 0
    ${EndIf}
    ${If} $R1 == 1
      StrCpy $InnoGone 1
      ${ExitDo}
    ${EndIf}
    IntOp $R0 $R0 + 1
    ${If} $R0 >= 180
      ${ExitDo}
    ${EndIf}
  ${Loop}
FunctionEnd

Function EnsurePrevUninstallerGone
  ${If} $PrevLocationNorm == ""
    Return
  ${EndIf}
  StrCpy $R0 0
  ${Do}
    ${IfNot} ${FileExists} "$PrevLocationNorm\Uninstall.exe"
      ${ExitDo}
    ${EndIf}
    Delete "$PrevLocationNorm\Uninstall.exe"
    ${IfNot} ${FileExists} "$PrevLocationNorm\Uninstall.exe"
      ${ExitDo}
    ${EndIf}
    Sleep 200
    IntOp $R0 $R0 + 1
    ${If} $R0 >= 25
      ${ExitDo}
    ${EndIf}
  ${Loop}
  ${If} ${FileExists} "$PrevLocationNorm\Uninstall.exe"
    StrCpy $InstallFailed 1
    StrCpy $InstallErrText "无法清理旧版卸载程序（可能仍在运行），已中止安装。请稍后重试。"
  ${EndIf}
FunctionEnd

Function MigratePrevious
  StrCpy $OldResultText "未发现已安装旧版，全新安装"
  ${If} $PrevFound == 0
    StrCpy $0 "event=migrate none"
    Call LogLine
    Return
  ${EndIf}
  StrCpy $R0 $PrevLocation
  Call NormalizeDir
  StrCpy $PrevLocationNorm $R2
  StrCpy $R0 $INSTDIR
  Call NormalizeDir
  StrCpy $CurNorm $R2
  ${If} $PrevLocationNorm == $CurNorm
    ${If} $Sandbox == 1
      ${If} $PrevName == $CurrentName
        StrCpy $OldResultText "已覆盖升级同目录安装（保留用户文件与配置）"
        StrCpy $0 "event=migrate overwrite-same-dir"
        Call LogLine
        Return
      ${EndIf}
    ${Else}
      ${If} $PrevType == 1
        StrCpy $OldResultText "已覆盖升级同目录安装（保留用户文件与配置）"
        StrCpy $0 "event=migrate overwrite-same-dir"
        Call LogLine
        Return
      ${EndIf}
    ${EndIf}
  ${EndIf}
  ${If} $MigrateOldEnabled == 0
    ${If} $PrevLocationNorm == $CurNorm
      StrCpy $InstallFailed 1
      StrCpy $InstallErrText "目标目录存在旧版安装。请先卸载旧版，或勾选「自动覆盖升级旧版本」后重试。"
      Return
    ${Else}
      StrCpy $OldResultText "未迁移旧版（已关闭自动覆盖升级）"
      StrCpy $0 "event=migrate skipped"
      Call LogLine
      Return
    ${EndIf}
  ${EndIf}
  Call ResolvePrevUninstaller
  ${If} $PrevUnResolved != ""
    ${If} $PrevType == 2
      StrCpy $0 "event=migrate inno-uninstall exe=$PrevUnResolved"
      Call LogLine
      ExecWait '"$PrevUnResolved" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART' $OldRc
      Call WaitInnoGone
      ${If} $InnoGone != 1
        StrCpy $InstallFailed 1
        StrCpy $InstallErrText "旧版卸载程序未在预期时间内完成，已中止安装。请先手动卸载旧版后重试。"
        Return
      ${EndIf}
    ${Else}
      StrCpy $PrevUnModeFlag "/CURRENTUSER"
      ${If} $PrevMode == 1
        StrCpy $PrevUnModeFlag "/ALLUSERS"
      ${EndIf}
      StrCpy $PrevUnArgs '"$PrevUnResolved" /S $PrevUnModeFlag'
      ${If} $Sandbox == 1
        StrCpy $PrevUnArgs '$PrevUnArgs /UNINSTALLSUBKEY=$PrevName'
      ${EndIf}
      StrCpy $PrevUnArgs '$PrevUnArgs _?=$PrevLocationNorm'
      StrCpy $0 "event=migrate nsis-uninstall args=$PrevUnArgs"
      Call LogLine
      ExecWait '$PrevUnArgs' $OldRc
      StrCpy $0 "event=migrate nsis-uninstall rc=$OldRc"
      Call LogLine
      ${If} $OldRc != 0
        StrCpy $InstallFailed 1
        StrCpy $InstallErrText "旧版卸载失败（退出码 $OldRc），已中止安装，未写入新文件。"
        Return
      ${EndIf}
    ${EndIf}
  ${EndIf}
  ${If} $PrevLocationNorm != ""
  ${AndIf} $PrevLocationNorm != $CurNorm
    StrCpy $SavedInstdir $INSTDIR
    StrCpy $INSTDIR $PrevLocationNorm
    !insertmacro UNINSTALL_DELETE_BODY
    !insertmacro PRE_CLEANUP_BODY
    Delete "$INSTDIR\Uninstall.exe"
    Delete "$INSTDIR\unins000.exe"
    Delete "$INSTDIR\unins000.dat"
    Delete "$INSTDIR\unins000.msg"
    RMDir "$INSTDIR\Netmusic.vst3\Contents\Resources\licenses"
    RMDir "$INSTDIR\Netmusic.vst3\Contents\Resources"
    RMDir "$INSTDIR\Netmusic.vst3\Contents\x86_64-win"
    RMDir "$INSTDIR\Netmusic.vst3\Contents"
    RMDir "$INSTDIR\Netmusic.vst3"
    RMDir "$INSTDIR"
    StrCpy $INSTDIR $SavedInstdir
  ${ElseIf} $PrevLocationNorm == $CurNorm
    Delete "$PrevLocationNorm\Uninstall.exe"
    Delete "$PrevLocationNorm\unins000.exe"
  ${EndIf}
  Call EnsurePrevUninstallerGone
  ${If} $InstallFailed == 1
    Return
  ${EndIf}
  ${If} $Sandbox == 1
    DeleteRegKey HKCU "${UNINSTALL_KEY_BASE}\$PrevName"
  ${Else}
    ${If} $PrevKeyHive == 1
      DeleteRegKey HKLM "${UNINSTALL_KEY_BASE}\$PrevName"
    ${Else}
      DeleteRegKey HKCU "${UNINSTALL_KEY_BASE}\$PrevName"
    ${EndIf}
  ${EndIf}
  StrCpy $OldResultText "已自动卸载旧版 $PrevVersion 并保留你的配置与登录状态"
  StrCpy $0 "event=migrate done"
  Call LogLine
FunctionEnd

Function WriteUninstallKey
  StrCpy $UninstallKey "${UNINSTALL_KEY_BASE}\$CurrentName"
  StrCpy $UseHklm 0
  ${If} $Sandbox == 0
  ${AndIf} $InstallMode == 1
    StrCpy $UseHklm 1
  ${EndIf}
  ${If} $UseHklm == 1
    DeleteRegKey HKLM "$UninstallKey"
  ${Else}
    DeleteRegKey HKCU "$UninstallKey"
  ${EndIf}
  StrCpy $R0 "/CURRENTUSER"
  ${If} $InstallMode == 1
    StrCpy $R0 "/ALLUSERS"
  ${EndIf}
  StrCpy $UninstallString '"$INSTDIR\Uninstall.exe" $R0'
  StrCpy $QuietString '"$INSTDIR\Uninstall.exe" /S $R0'
  ${If} $Sandbox == 1
    StrCpy $UninstallString '$UninstallString /UNINSTALLSUBKEY=$CurrentName'
    StrCpy $QuietString '$QuietString /UNINSTALLSUBKEY=$CurrentName'
  ${EndIf}
  !insertmacro WRITE_UNINSTALL_VAL "DisplayName" '"${T_UNINSTALL_DISPLAY_NAME}"'
  !insertmacro WRITE_UNINSTALL_VAL "DisplayVersion" '"${T_APP_VERSION}"'
  !insertmacro WRITE_UNINSTALL_VAL "Publisher" '"${T_APP_PUBLISHER}"'
  !insertmacro WRITE_UNINSTALL_VAL "URLInfoAbout" '"${T_APP_PUBLISHER_URL}"'
  !insertmacro WRITE_UNINSTALL_VAL "InstallLocation" '"$INSTDIR"'
  !insertmacro WRITE_UNINSTALL_VAL "DisplayIcon" '"$INSTDIR\Netmusic.vst3\Contents\x86_64-win\Netmusic.vst3"'
  !insertmacro WRITE_UNINSTALL_VAL "UninstallString" '"$UninstallString"'
  !insertmacro WRITE_UNINSTALL_VAL "QuietUninstallString" '"$QuietString"'
  !insertmacro WRITE_UNINSTALL_DWORD "InstallMode" $InstallMode
  !insertmacro WRITE_UNINSTALL_DWORD "NoModify" 1
  !insertmacro WRITE_UNINSTALL_DWORD "NoRepair" 1
  !insertmacro WRITE_UNINSTALL_DWORD "NetmusicFlMode" 0
FunctionEnd

; ---------------------------------------------------------------------------
; Installer: FL registration, old metadata carry-over, main install work
; ---------------------------------------------------------------------------
Function ReadOldFlMeta
  StrCpy $UninstallKey "${UNINSTALL_KEY_BASE}\$CurrentName"
  StrCpy $UseHklm 0
  ${If} $Sandbox == 0
  ${AndIf} $InstallMode == 1
    StrCpy $UseHklm 1
  ${EndIf}
  StrCpy $OldFlMode 0
  StrCpy $OldFlSubkey ""
  StrCpy $OldFlPath ""
  StrCpy $OldFlOrigPlug 0
  StrCpy $OldFlOrigSel 0
  StrCpy $OldFlCountChanged 0
  StrCpy $OldFlOrigCount 0
  StrCpy $OldFlNewCount 0
  StrCpy $OldFlOrigCountMissing 0
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlMode" $OldFlMode
  IfErrors 0 +2
    StrCpy $OldFlMode 0
  !insertmacro READ_UNINSTALL_VAL "NetmusicFlSubkey" $OldFlSubkey
  !insertmacro READ_UNINSTALL_VAL "NetmusicFlPath" $OldFlPath
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlOrigPlugclass" $OldFlOrigPlug
  IfErrors 0 +2
    StrCpy $OldFlOrigPlug 0
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlOrigSelected" $OldFlOrigSel
  IfErrors 0 +2
    StrCpy $OldFlOrigSel 0
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlCountChanged" $OldFlCountChanged
  IfErrors 0 +2
    StrCpy $OldFlCountChanged 0
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlOrigCount" $OldFlOrigCount
  IfErrors 0 +2
    StrCpy $OldFlOrigCount 0
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlNewCount" $OldFlNewCount
  IfErrors 0 +2
    StrCpy $OldFlNewCount 0
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlOrigCountMissing" $OldFlOrigCountMissing
  IfErrors 0 +2
    StrCpy $OldFlOrigCountMissing 0
FunctionEnd

Function WriteFlMeta
  !insertmacro WRITE_UNINSTALL_VAL "NetmusicFlRegKey" '"$FlBaseKey"'
  !insertmacro WRITE_UNINSTALL_DWORD "NetmusicFlMode" $FlFinalMode
  ${If} $FlFinalMode != 0
    !insertmacro WRITE_UNINSTALL_VAL "NetmusicFlSubkey" '"$FlFinalSlot"'
    !insertmacro WRITE_UNINSTALL_VAL "NetmusicFlPath" '"$FlFinalPath"'
    !insertmacro WRITE_UNINSTALL_DWORD "NetmusicFlOrigPlugclass" $FlFinalOrigPlug
    !insertmacro WRITE_UNINSTALL_DWORD "NetmusicFlOrigSelected" $FlFinalOrigSel
    ${If} $FlFinalMode == 1
      !insertmacro WRITE_UNINSTALL_DWORD "NetmusicFlCountChanged" $FlFinalCountChanged
      ${If} $FlFinalCountChanged == 1
        !insertmacro WRITE_UNINSTALL_DWORD "NetmusicFlOrigCount" $FlFinalOrigCount
        !insertmacro WRITE_UNINSTALL_DWORD "NetmusicFlNewCount" $FlFinalNewCount
        !insertmacro WRITE_UNINSTALL_DWORD "NetmusicFlOrigCountMissing" $FlFinalOrigCountMissing
      ${EndIf}
    ${EndIf}
  ${Else}
    !insertmacro DELETE_UNINSTALL_VAL "NetmusicFlSubkey"
    !insertmacro DELETE_UNINSTALL_VAL "NetmusicFlPath"
    !insertmacro DELETE_UNINSTALL_VAL "NetmusicFlOrigPlugclass"
    !insertmacro DELETE_UNINSTALL_VAL "NetmusicFlOrigSelected"
    !insertmacro DELETE_UNINSTALL_VAL "NetmusicFlCountChanged"
    !insertmacro DELETE_UNINSTALL_VAL "NetmusicFlOrigCount"
    !insertmacro DELETE_UNINSTALL_VAL "NetmusicFlNewCount"
    !insertmacro DELETE_UNINSTALL_VAL "NetmusicFlOrigCountMissing"
  ${EndIf}
FunctionEnd

Function DoFlRegister
  StrCpy $FlFinalMode 0
  StrCpy $FlFinalSlot ""
  StrCpy $FlFinalPath ""
  StrCpy $FlFinalOrigPlug 0
  StrCpy $FlFinalOrigSel 0
  StrCpy $FlFinalCountChanged 0
  StrCpy $FlFinalOrigCount 0
  StrCpy $FlFinalNewCount 0
  StrCpy $FlFinalOrigCountMissing 0
  StrCpy $FlCarry 0
  StrCpy $FlResultText "未开启（/NOFLPATH=1 或已取消勾选）"
  ${If} $DoFlPath == 0
    Call WriteFlMeta
    StrCpy $0 "event=fl-register mode=0 reason=disabled"
    Call LogLine
    Return
  ${EndIf}
  StrCpy $R0 $INSTDIR
  Call NormalizeDir
  StrCpy $FlTargetPath "$R2\"
  StrCpy $FlListKey "$FlBaseKey\List"
  StrCpy $FlMaxIdx -1
  StrCpy $FlExactIdx -1
  StrCpy $FlFreeIdx -1
  StrCpy $FlExactCustom 0
  StrCpy $FlExactPlug 0
  StrCpy $FlExactSel 0
  StrCpy $FlEnumIdx 0
  ${Do}
    EnumRegKey $R0 HKCU "$FlListKey" $FlEnumIdx
    ${If} $R0 == ""
      ${ExitDo}
    ${EndIf}
    StrCpy $FlEnumName $R0
    IntOp $FlEnumIdx $FlEnumIdx + 1
    ${If} $FlEnumIdx > 1024
      ${ExitDo}
    ${EndIf}
    StrCpy $R0 $FlEnumName
    Call IsNumeric
    ${If} $R2 != 1
      ${Continue}
    ${EndIf}
    StrCpy $FlSlot $R3
    ${If} $FlSlot > $FlMaxIdx
      StrCpy $FlMaxIdx $FlSlot
    ${EndIf}
    ; Normalize the slot path BEFORE reading custom/plugclass/selected: EnsureTrailSlash
    ; clobbers $R1..$R4.
    ReadRegStr $R5 HKCU "$FlListKey\$FlEnumName" "path"
    ${If} $R5 != ""
      StrCpy $R0 $R5
      Call EnsureTrailSlash
      StrCpy $R5 $R0
    ${EndIf}
    ClearErrors
    ReadRegDWORD $R4 HKCU "$FlListKey\$FlEnumName" "custom"
    IfErrors 0 +2
      StrCpy $R4 0
    ClearErrors
    ReadRegDWORD $R6 HKCU "$FlListKey\$FlEnumName" "plugclass"
    IfErrors 0 +2
      StrCpy $R6 0
    ClearErrors
    ReadRegDWORD $R7 HKCU "$FlListKey\$FlEnumName" "selected"
    IfErrors 0 +2
      StrCpy $R7 0
    ${If} $R5 != ""
      ${If} $R5 == $FlTargetPath
        ${If} $FlExactIdx == -1
          StrCpy $FlExactIdx $FlSlot
          StrCpy $FlExactCustom $R4
          StrCpy $FlExactPlug $R6
          StrCpy $FlExactSel $R7
        ${EndIf}
      ${EndIf}
    ${Else}
      ${If} $R4 == 1
        ${If} $FlFreeIdx == -1
          StrCpy $FlFreeIdx $FlSlot
        ${ElseIf} $FlSlot < $FlFreeIdx
          StrCpy $FlFreeIdx $FlSlot
        ${EndIf}
      ${EndIf}
    ${EndIf}
  ${Loop}
  ${If} $FlExactIdx >= 0
    ${If} $FlExactCustom == 0
      StrCpy $FlResultText "内建搜索路径已包含该目录，无需修改"
      StrCpy $0 "event=fl-register mode=0 reason=builtin"
      Call LogLine
      Call WriteFlMeta
      Return
    ${EndIf}
    ${If} $FlExactPlug == 7
    ${AndIf} $FlExactSel == 1
      ${If} $OldFlMode != 0
      ${AndIf} $OldFlSubkey == $FlExactIdx
      ${AndIf} $OldFlPath == $FlTargetPath
        StrCpy $FlCarry 1
        StrCpy $FlFinalMode $OldFlMode
        StrCpy $FlFinalSlot $OldFlSubkey
        StrCpy $FlFinalPath $OldFlPath
        StrCpy $FlFinalOrigPlug $OldFlOrigPlug
        StrCpy $FlFinalOrigSel $OldFlOrigSel
        StrCpy $FlFinalCountChanged $OldFlCountChanged
        StrCpy $FlFinalOrigCount $OldFlOrigCount
        StrCpy $FlFinalNewCount $OldFlNewCount
        StrCpy $FlFinalOrigCountMissing $OldFlOrigCountMissing
        StrCpy $FlResultText "搜索路径已存在且为 VST3 类型，沿用既有登记"
      ${Else}
        StrCpy $FlResultText "搜索路径已存在且为 VST3 类型，无需修改"
      ${EndIf}
      StrCpy $0 "event=fl-register mode=$FlFinalMode carry=$FlCarry slot=$FlExactIdx"
      Call LogLine
      Call WriteFlMeta
      Return
    ${EndIf}
    StrCpy $FlFinalMode 3
    StrCpy $FlFinalSlot $FlExactIdx
    StrCpy $FlFinalPath $FlTargetPath
    StrCpy $FlFinalOrigPlug $FlExactPlug
    StrCpy $FlFinalOrigSel $FlExactSel
    WriteRegDWORD HKCU "$FlListKey\$FlExactIdx" "plugclass" 7
    WriteRegDWORD HKCU "$FlListKey\$FlExactIdx" "selected" 1
    StrCpy $FlResultText "已将现有槽位修正为 VST3 类型（plugclass=7）"
  ${ElseIf} $FlFreeIdx >= 0
    StrCpy $FlSlotKey "$FlListKey\$FlFreeIdx"
    ClearErrors
    ReadRegDWORD $FlOrigPlug HKCU "$FlSlotKey" "plugclass"
    IfErrors 0 +2
      StrCpy $FlOrigPlug 0
    ClearErrors
    ReadRegDWORD $FlOrigSel HKCU "$FlSlotKey" "selected"
    IfErrors 0 +2
      StrCpy $FlOrigSel 0
    WriteRegStr HKCU "$FlSlotKey" "path" "$FlTargetPath"
    WriteRegDWORD HKCU "$FlSlotKey" "custom" 1
    WriteRegDWORD HKCU "$FlSlotKey" "plugclass" 7
    WriteRegDWORD HKCU "$FlSlotKey" "selected" 1
    StrCpy $FlFinalMode 2
    StrCpy $FlFinalSlot $FlFreeIdx
    StrCpy $FlFinalPath $FlTargetPath
    StrCpy $FlFinalOrigPlug $FlOrigPlug
    StrCpy $FlFinalOrigSel $FlOrigSel
    StrCpy $FlResultText "已复用空闲槽位并登记为 VST3 类型（plugclass=7）"
  ${Else}
    IntOp $FlSlot $FlMaxIdx + 1
    StrCpy $FlSlotKey "$FlListKey\$FlSlot"
    StrCpy $FlOrigPlug 0
    StrCpy $FlOrigSel 0
    StrCpy $FlCountChanged 0
    StrCpy $FlOrigCountMissing 0
    StrCpy $FlOrigCount 0
    StrCpy $FlNewCount 0
    ClearErrors
    ReadRegDWORD $FlOrigCount HKCU "$FlListKey" "Count"
    IfErrors 0 +2
      StrCpy $FlOrigCountMissing 1
    WriteRegStr HKCU "$FlSlotKey" "path" "$FlTargetPath"
    WriteRegDWORD HKCU "$FlSlotKey" "custom" 1
    WriteRegDWORD HKCU "$FlSlotKey" "plugclass" 7
    WriteRegDWORD HKCU "$FlSlotKey" "selected" 1
    ${If} $FlOrigCountMissing == 1
      WriteRegDWORD HKCU "$FlListKey" "Count" $FlSlot
      StrCpy $FlCountChanged 1
      StrCpy $FlNewCount $FlSlot
    ${ElseIf} $FlOrigCount < $FlSlot
      WriteRegDWORD HKCU "$FlListKey" "Count" $FlSlot
      StrCpy $FlCountChanged 1
      StrCpy $FlNewCount $FlSlot
    ${EndIf}
    StrCpy $FlFinalMode 1
    StrCpy $FlFinalSlot $FlSlot
    StrCpy $FlFinalPath $FlTargetPath
    StrCpy $FlFinalOrigPlug 0
    StrCpy $FlFinalOrigSel 0
    StrCpy $FlFinalCountChanged $FlCountChanged
    StrCpy $FlFinalOrigCount $FlOrigCount
    StrCpy $FlFinalNewCount $FlNewCount
    StrCpy $FlFinalOrigCountMissing $FlOrigCountMissing
    StrCpy $FlResultText "已新建搜索路径槽位并登记为 VST3 类型（plugclass=7）"
  ${EndIf}
  StrCpy $0 "event=fl-register mode=$FlFinalMode slot=$FlFinalSlot path=$FlFinalPath"
  Call LogLine
  Call WriteFlMeta
FunctionEnd

Function UiSetProgress
  ; $0 = pct, $1 = stage text
  StrCpy $StageText $1
  ${If} $HPage == ""
    Return
  ${EndIf}
  ${If} $P3Stage != ""
    ${NSD_SetText} $P3Stage $1
  ${EndIf}
  ${If} $P3Pct != ""
    StrCpy $R1 "$0%"
    ${NSD_SetText} $P3Pct $R1
  ${EndIf}
  ${If} $P3Fill != ""
    IntOp $R2 672 * $Dpi
    IntOp $R2 $R2 / 96
    IntOp $R3 $R2 * $0
    IntOp $R3 $R3 / 100
    IntOp $R4 6 * $Dpi
    IntOp $R4 $R4 / 96
    ${If} $R3 < 1
      StrCpy $R3 1
    ${EndIf}
    System::Call 'user32::SetWindowPos(p $P3Fill, p 0, i 0, i 0, i $R3, i $R4, i 0x0016)'
  ${EndIf}
  System::Call 'user32::RedrawWindow(p $HPage, p 0, p 0, i 0x0185)'
FunctionEnd

Function UiSetTag
  ; $R0 = tag hwnd, $R1 = text hwnd, $R2 = 0 pending / 1 running / 2 ok / 3 err
  ${If} $R0 == ""
    Return
  ${EndIf}
  ${If} $R2 == 1
    SetCtlColors $R0 ${C_ACCENT} ${C_BG}
    ${NSD_SetText} $R0 "[..]"
  ${ElseIf} $R2 == 2
    SetCtlColors $R0 ${C_OK} ${C_BG}
    ${NSD_SetText} $R0 "[OK]"
  ${ElseIf} $R2 == 3
    SetCtlColors $R0 ${C_ERR} ${C_BG}
    ${NSD_SetText} $R0 "[!!]"
  ${Else}
    SetCtlColors $R0 ${C_DIM} ${C_BG}
    ${NSD_SetText} $R0 "[--]"
  ${EndIf}
  ${If} $R1 != ""
    ${If} $R2 == 1
      SetCtlColors $R1 ${C_TEXT} ${C_BG}
    ${ElseIf} $R2 == 3
      SetCtlColors $R1 ${C_ERR} ${C_BG}
    ${Else}
      SetCtlColors $R1 ${C_SUB} ${C_BG}
    ${EndIf}
  ${EndIf}
  System::Call 'user32::InvalidateRect(p $R0, p 0, i 1)'
  System::Call 'user32::UpdateWindow(p $R0)'
FunctionEnd

Function UpdateCheckBox
  ; $R0 = box outer, $R1 = inner, $R2 = value 0/1
  ${If} $R0 == ""
    Return
  ${EndIf}
  ${If} $R2 == 1
    SetCtlColors $R0 ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $R1 ${C_WHITE} ${C_ACCENT}
    ${NSD_SetText} $R1 "✓"
  ${Else}
    SetCtlColors $R0 ${C_STRONG} ${C_STRONG}
    SetCtlColors $R1 ${C_WHITE} ${C_GROOVE}
    ${NSD_SetText} $R1 ""
  ${EndIf}
  System::Call 'user32::InvalidateRect(p $R0, p 0, i 1)'
  System::Call 'user32::UpdateWindow(p $R0)'
  System::Call 'user32::InvalidateRect(p $R1, p 0, i 1)'
  System::Call 'user32::UpdateWindow(p $R1)'
FunctionEnd

Function UpdateModeCards
  ${If} $InstallModeSel == 0
    SetCtlColors $CAFrame ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $CABar ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $CARadioOuter ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $CARadioDot ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $CBFrame ${C_LINE} ${C_LINE}
    SetCtlColors $CBBar ${C_CARD} ${C_CARD}
    SetCtlColors $CBRadioOuter ${C_STRONG} ${C_STRONG}
    SetCtlColors $CBRadioDot ${C_GROOVE} ${C_GROOVE}
  ${Else}
    SetCtlColors $CAFrame ${C_LINE} ${C_LINE}
    SetCtlColors $CABar ${C_CARD} ${C_CARD}
    SetCtlColors $CARadioOuter ${C_STRONG} ${C_STRONG}
    SetCtlColors $CARadioDot ${C_GROOVE} ${C_GROOVE}
    SetCtlColors $CBFrame ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $CBBar ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $CBRadioOuter ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $CBRadioDot ${C_ACCENT} ${C_ACCENT}
  ${EndIf}
  ${If} $HPage != ""
    System::Call 'user32::RedrawWindow(p $HPage, p 0, p 0, i 0x0185)'
  ${EndIf}
FunctionEnd

Function RefreshP2Error
  ${If} $P2Error != ""
    ${NSD_SetText} $P2Error $P2ErrorText
  ${EndIf}
FunctionEnd

Function DoInstall
  StrCpy $InstallFailed 0
  StrCpy $InstallErrText ""
  StrCpy $FinalExitCode 0
  StrCpy $FlResultText ""
  StrCpy $OldResultText "未发现已安装旧版，全新安装"
  StrCpy $0 2
  StrCpy $1 "准备安装…"
  Call UiSetProgress
  Call ReadOldFlMeta
  ${If} ${Silent}
  ${AndIf} $AutoUpdateFlow == 1
  ${AndIf} $PidHandle != 0
    Call WaitForPidSilent
    ${If} $InstallFailed == 1
      Call FinishInstallFailed
      Return
    ${EndIf}
  ${EndIf}
  StrCpy $R0 $P3Tag1
  StrCpy $R1 $P3Text1
  StrCpy $R2 1
  Call UiSetTag
  StrCpy $0 6
  StrCpy $1 "清理旧版与历史残留…"
  Call UiSetProgress
  Call MigratePrevious
  ${If} $InstallFailed == 1
    StrCpy $R0 $P3Tag1
    StrCpy $R1 $P3Text1
    StrCpy $R2 3
    Call UiSetTag
    Call FinishInstallFailed
    Return
  ${EndIf}
  StrCpy $R0 $P3Tag1
  StrCpy $R1 $P3Text1
  StrCpy $R2 2
  Call UiSetTag
  StrCpy $R0 $P3Tag2
  StrCpy $R1 $P3Text2
  StrCpy $R2 1
  Call UiSetTag
  StrCpy $0 20
  StrCpy $1 "清理旧版残留文件…"
  Call UiSetProgress
  CreateDirectory "$INSTDIR"
  !insertmacro PRE_CLEANUP_BODY
  StrCpy $0 28
  StrCpy $1 "正在写入音频引擎与模型…"
  Call UiSetProgress
  SetOutPath "$INSTDIR"
  !insertmacro INSTALL_FILES_BODY
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  ${IfNot} ${FileExists} "$INSTDIR\Netmusic.vst3\Contents\x86_64-win\Netmusic.vst3"
    StrCpy $InstallFailed 1
    StrCpy $InstallErrText "写入安装文件失败：请检查磁盘空间与目录写入权限后重试。"
    StrCpy $R0 $P3Tag2
    StrCpy $R1 $P3Text2
    StrCpy $R2 3
    Call UiSetTag
    Call FinishInstallFailed
    Return
  ${EndIf}
  ${IfNot} ${FileExists} "$INSTDIR\Uninstall.exe"
    StrCpy $InstallFailed 1
    StrCpy $InstallErrText "写入卸载程序失败：请检查磁盘空间与目录写入权限后重试。"
    StrCpy $R0 $P3Tag2
    StrCpy $R1 $P3Text2
    StrCpy $R2 3
    Call UiSetTag
    Call FinishInstallFailed
    Return
  ${EndIf}
  StrCpy $R0 $P3Tag2
  StrCpy $R1 $P3Text2
  StrCpy $R2 2
  Call UiSetTag
  StrCpy $R0 $P3Tag3
  StrCpy $R1 $P3Text3
  StrCpy $R2 1
  Call UiSetTag
  StrCpy $0 72
  StrCpy $1 "写入卸载信息与元数据…"
  Call UiSetProgress
  Call WriteUninstallKey
  StrCpy $R0 $P3Tag3
  StrCpy $R1 $P3Text3
  StrCpy $R2 2
  Call UiSetTag
  StrCpy $R0 $P3Tag4
  StrCpy $R1 $P3Text4
  StrCpy $R2 1
  Call UiSetTag
  StrCpy $0 86
  StrCpy $1 "登记 FL Studio VST3 搜索路径…"
  Call UiSetProgress
  Call DoFlRegister
  StrCpy $R0 $P3Tag4
  StrCpy $R1 $P3Text4
  StrCpy $R2 2
  Call UiSetTag
  StrCpy $0 100
  StrCpy $1 "安装完成"
  Call UiSetProgress
  StrCpy $FinalExitCode 0
  ${If} $ElevatedChild == 1
    Call WriteExitCodeFile
  ${EndIf}
  StrCpy $0 "event=install ok dir=$INSTDIR mode=$InstallMode flmode=$FlFinalMode"
  Call LogLine
FunctionEnd

; ---------------------------------------------------------------------------
; Installer pages: 00 wait (auto update) / 01 mode / 02 dir+FL / 03 progress / 04 finish
; ---------------------------------------------------------------------------
Page custom WaitCreate WaitLeave
Page custom P1Create P1Leave
Page custom P2Create P2Leave
Page custom P3Create P3Leave
Page custom P4Create P4Leave

Function WaitCreate
  ${If} $AutoUpdateFlow != 1
    Abort
  ${EndIf}
  StrCpy $CurPage 0
  StrCpy $RailActive 0
  StrCpy $HPage ""
  StrCpy $WaitFill ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  Call BuildRail
  !insertmacro MKKICK "UPDATE / WAIT"
  !insertmacro MKTEXT 204 44 600 32 ${STY_L} "等待 FL Studio 退出" $0 $FntTitle ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 204 86 676 44 ${STY_L} "正在等待宿主进程（PID $WaitPid）退出后自动完成覆盖安装。请先保存工程并关闭 FL Studio；安装器不会强行结束该进程。" $0 $FntBody ${C_SUB} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 152 672 4 "" $WaitTrack
  SetCtlColors $WaitTrack ${C_GROOVE} ${C_GROOVE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 152 8 4 "" $WaitFill
  SetCtlColors $WaitFill ${C_ACCENT} ${C_ACCENT}
  !insertmacro MKTEXT 204 174 672 18 ${STY_L} "最长等待 30 分钟；超时会自动取消本次自动更新，稍后仍可手动运行安装程序。" $0 $FntSmall ${C_DIM} ${C_BG}
  !insertmacro MKFOOTER "自动更新：插件已下载并校验新版本，安装器等待宿主退出后覆盖安装。"
  !insertmacro MKSECBTN 636 512 100 34 "取消" $WaitCancelOut $WaitCancelIn $FntBtn
  ${NSD_OnClick} $WaitCancelOut OnWaitCancel
  ${NSD_OnClick} $WaitCancelIn OnWaitCancel
  System::Call 'kernel32::GetTickCount() i .r0'
  StrCpy $WaitStartTick $0
  StrCpy $WaitAnim 0
  ${NSD_CreateTimer} WaitTick 400
  Call FixZOrder
  nsDialogs::Show
FunctionEnd

Function WaitTick
  ${If} $PidHandle == 0
    ${NSD_KillTimer} WaitTick
    SendMessage $HWNDPARENT ${WM_COMMAND} 1 0
    Return
  ${EndIf}
  System::Call 'kernel32::GetExitCodeProcess(p $PidHandle, *i .r1) i .r2'
  ${If} $1 != 259
    System::Call 'kernel32::CloseHandle(p $PidHandle)'
    StrCpy $PidHandle 0
    ${NSD_KillTimer} WaitTick
    SendMessage $HWNDPARENT ${WM_COMMAND} 1 0
    Return
  ${EndIf}
  System::Call 'kernel32::GetTickCount() i .r0'
  IntOp $R0 $R0 - $WaitStartTick
  ${If} $R0 > 1800000
    ${NSD_KillTimer} WaitTick
    SetErrorLevel 124
    SendMessage $HWNDPARENT ${WM_CLOSE} 0 0
  ${EndIf}
  ${If} $WaitFill != ""
    IntOp $R1 $R0 / 12
    IntOp $R1 $R1 % 672
    ${If} $R1 < 12
      StrCpy $R1 12
    ${EndIf}
    IntOp $R1 $R1 * $Dpi
    IntOp $R1 $R1 / 96
    IntOp $R2 4 * $Dpi
    IntOp $R2 $R2 / 96
    System::Call 'user32::SetWindowPos(p $WaitFill, p 0, i 0, i 0, i $R1, i $R2, i 0x0016)'
  ${EndIf}
FunctionEnd

Function WaitLeave
  ${NSD_KillTimer} WaitTick
FunctionEnd

Function OnWaitCancel
  Pop $0
  SetErrorLevel 1223
  SendMessage $HWNDPARENT ${WM_CLOSE} 0 0
FunctionEnd

; ---------------------------------------------------------------------------
; 01 安装方式
; ---------------------------------------------------------------------------
Function P1Create
  ${If} $AutoUpdateFlow == 1
    Abort
  ${EndIf}
  StrCpy $CurPage 1
  StrCpy $RailActive 1
  StrCpy $HPage ""
  StrCpy $CAFrame ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  Call BuildRail
  !insertmacro MKKICK "STEP 01 / 04"
  !insertmacro MKTEXT 204 44 600 32 ${STY_L} "选择安装方式" $0 $FntTitle ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 204 86 676 20 ${STY_LE} "仅当前用户安装无需管理员权限；为所有用户安装会写入系统 VST3 目录并请求 UAC 提权。" $0 $FntBody ${C_SUB} ${C_BG}
  ; --- card A: CurrentUser ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 130 328 120 "" $CAFrame
  SetCtlColors $CAFrame ${C_LINE} ${C_LINE}
  ${NSD_OnClick} $CAFrame OnPickCU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 205 131 326 118 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_CARD}
  ${NSD_OnClick} $0 OnPickCU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 205 131 3 118 "" $CABar
  SetCtlColors $CABar ${C_CARD} ${C_CARD}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 224 150 16 16 "" $CARadioOuter
  SetCtlColors $CARadioOuter ${C_STRONG} ${C_STRONG}
  ${NSD_OnClick} $CARadioOuter OnPickCU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 228 152 8 8 "" $CARadioDot
  SetCtlColors $CARadioDot ${C_GROOVE} ${C_GROOVE}
  ${NSD_OnClick} $CARadioDot OnPickCU
  !insertmacro MKTEXT 250 146 262 22 ${STY_LM} "仅当前用户（推荐）" $0 $FntCard ${C_TEXT} ${C_CARD}
  ${NSD_OnClick} $0 OnPickCU
  !insertmacro MKTEXT 224 174 292 18 ${STY_LM} "免管理员权限 · 无需 UAC" $0 $FntSmall ${C_OK} ${C_CARD}
  ${NSD_OnClick} $0 OnPickCU
  !insertmacro MKTEXT 224 196 292 48 ${STY_L} "安装到 %LOCALAPPDATA%\Programs\Common\VST3\Netmusic，只影响当前账户，最适合个人电脑。" $0 $FntSmall ${C_SUB} ${C_CARD}
  ${NSD_OnClick} $0 OnPickCU
  ; --- card B: AllUsers ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 552 130 328 120 "" $CBFrame
  SetCtlColors $CBFrame ${C_LINE} ${C_LINE}
  ${NSD_OnClick} $CBFrame OnPickAU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 553 131 326 118 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_CARD}
  ${NSD_OnClick} $0 OnPickAU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 553 131 3 118 "" $CBBar
  SetCtlColors $CBBar ${C_CARD} ${C_CARD}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 572 150 16 16 "" $CBRadioOuter
  SetCtlColors $CBRadioOuter ${C_STRONG} ${C_STRONG}
  ${NSD_OnClick} $CBRadioOuter OnPickAU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 576 152 8 8 "" $CBRadioDot
  SetCtlColors $CBRadioDot ${C_GROOVE} ${C_GROOVE}
  ${NSD_OnClick} $CBRadioDot OnPickAU
  !insertmacro MKTEXT 598 146 262 22 ${STY_LM} "为所有用户安装" $0 $FntCard ${C_TEXT} ${C_CARD}
  ${NSD_OnClick} $0 OnPickAU
  !insertmacro MKTEXT 572 174 292 18 ${STY_LM} "需要管理员权限（会弹出 UAC）" $0 $FntSmall ${C_WARN} ${C_CARD}
  ${NSD_OnClick} $0 OnPickAU
  !insertmacro MKTEXT 572 196 292 48 ${STY_L} "安装到 C:\Program Files\Common Files\VST3\Netmusic，对本机所有账户可见。" $0 $FntSmall ${C_SUB} ${C_CARD}
  ${NSD_OnClick} $0 OnPickAU
  Call UpdateModeCards
  ; --- info panel ---
  !insertmacro MKTEXT 204 264 300 22 ${STY_LM} "安装前说明" $0 $FntCard ${C_TEXT} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 288 676 182 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreateClass EDIT ${STY_INFO} ${EX_NONE} 205 292 674 174 "" $InfoEdit
  SetCtlColors $InfoEdit ${C_SUB} ${C_GROOVE}
  SendMessage $InfoEdit ${WM_SETFONT} $FntSmall 1
  SendMessage $InfoEdit 0x00D3 3 0x80008
  ${NSD_SetText} $InfoEdit "$InfoBeforeText"
  SendMessage $InfoEdit ${EM_SETREADONLY} 1 0
  !insertmacro MKTEXT 204 478 676 18 ${STY_LE} "要点：免管理员模式只写当前账户；运行时数据固定在 %LOCALAPPDATA%\NetmusicVST 且卸载保留；FL 搜索路径可自动登记并精确回滚。" $0 $FntSmall ${C_DIM} ${C_BG}
  ; --- footer ---
  !insertmacro MKFOOTER "提示：安装不会修改你的网易云登录状态、配置与缓存。"
  !insertmacro MKSECBTN 636 512 100 34 "取消" $P1CancelOut $P1CancelIn $FntBtn
  ${NSD_OnClick} $P1CancelOut OnP1Cancel
  ${NSD_OnClick} $P1CancelIn OnP1Cancel
  !insertmacro MKPRIBTN 748 512 132 34 "下一步  →" $P1Next $FntBtn
  ${NSD_OnClick} $P1Next OnP1Next
  Call FixZOrder
  nsDialogs::Show
FunctionEnd

Function P1Leave
FunctionEnd

Function OnPickCU
  Pop $0
  StrCpy $InstallModeSel 0
  Call UpdateModeCards
FunctionEnd

Function OnPickAU
  Pop $0
  StrCpy $InstallModeSel 1
  Call UpdateModeCards
FunctionEnd

Function OnP1Next
  Pop $0
  StrCpy $InstallMode $InstallModeSel
  SendMessage $HWNDPARENT ${WM_COMMAND} 1 0
FunctionEnd

Function OnP1Cancel
  Pop $0
  SetErrorLevel 1223
  SendMessage $HWNDPARENT ${WM_CLOSE} 0 0
FunctionEnd

; ---------------------------------------------------------------------------
; 02 目录与扫描
; ---------------------------------------------------------------------------
Function P2Create
  ${If} $AutoUpdateFlow == 1
    Abort
  ${EndIf}
  StrCpy $CurPage 2
  StrCpy $RailActive 2
  StrCpy $HPage ""
  StrCpy $DirEdit ""
  StrCpy $P2Error ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  Call BuildRail
  !insertmacro MKKICK "STEP 02 / 04"
  !insertmacro MKTEXT 204 44 600 32 ${STY_L} "目录与扫描" $0 $FntTitle ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 204 84 676 20 ${STY_LE} "确认安装目录，并选择是否让安装器自动登记 FL Studio 的 VST3 搜索路径。" $0 $FntBody ${C_SUB} ${C_BG}
  StrCpy $ModeSummary "安装模式：仅当前用户（免管理员）"
  ${If} $InstallModeSel == 1
    StrCpy $ModeSummary "安装模式：为所有用户（需要管理员权限）"
  ${EndIf}
  !insertmacro MKTEXT 204 108 460 20 ${STY_LM} "$ModeSummary" $0 $FntBody ${C_ACCENT} ${C_BG}
  !insertmacro MKTEXT 204 132 300 18 ${STY_LM} "安装目录" $0 $FntSmall ${C_SUB} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 151 528 34 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreateClass EDIT ${STY_EDIT} ${EX_NONE} 205 152 526 32 "" $DirEdit
  SetCtlColors $DirEdit ${C_TEXT} ${C_GROOVE}
  SendMessage $DirEdit ${WM_SETFONT} $FntBody 1
  SendMessage $DirEdit 0x00D3 3 0x60006
  Call ComputeAutoDir
  ${If} $DirUserEdited != 1
    StrCpy $DirChosen $DirAutoValue
  ${EndIf}
  ${NSD_SetText} $DirEdit "$DirChosen"
  ${NSD_OnNotify} $DirEdit OnP2Change
  !insertmacro MKSECBTN 748 151 132 32 "浏览…" $P2BrowseOut $P2BrowseIn $FntBtn
  ${NSD_OnClick} $P2BrowseOut OnP2Browse
  ${NSD_OnClick} $P2BrowseIn OnP2Browse
  ; --- FL card ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 196 676 150 "" $0
  SetCtlColors $0 ${C_CARD} ${C_CARD}
  ${If} $FlDetected == 1
    !insertmacro DipCreate ${STY_L} ${EX_NONE} 220 214 10 10 "" $FlLed
    SetCtlColors $FlLed ${C_OK} ${C_OK}
    StrCpy $R0 "已检测到 FL Studio"
  ${Else}
    !insertmacro DipCreate ${STY_L} ${EX_NONE} 220 214 10 10 "" $FlLed
    SetCtlColors $FlLed ${C_DIM} ${C_DIM}
    StrCpy $R0 "未检测到 FL Studio（仍可安装，稍后可在 FL 中手动添加搜索路径）"
  ${EndIf}
  !insertmacro MKTEXT 238 208 620 18 ${STY_L} "$R0" $FlLedText $FntCard ${C_TEXT} ${C_CARD}
  !insertmacro MKTEXT 220 230 640 16 ${STY_LE} "$FlPathDisplay" $FlPathText $FntSmall ${C_DIM} ${C_CARD}
  !insertmacro MKCHECK 220 254 "自动登记 FL Studio VST3 搜索路径（plugclass=7，卸载精确回滚）" 620 $CkFlBox $CkFlIn $CkFlText $FntBody
  StrCpy $R0 $CkFlBox
  StrCpy $R1 $CkFlIn
  StrCpy $R2 $DoFlPath
  Call UpdateCheckBox
  ${NSD_OnClick} $CkFlBox OnToggleFl
  ${NSD_OnClick} $CkFlIn OnToggleFl
  ${NSD_OnClick} $CkFlText OnToggleFl
  !insertmacro MKCHECK 220 282 "自动覆盖升级旧版本（保留用户文件与配置）" 620 $CkMigBox $CkMigIn $CkMigText $FntBody
  StrCpy $R0 $CkMigBox
  StrCpy $R1 $CkMigIn
  StrCpy $R2 $MigrateOldEnabled
  Call UpdateCheckBox
  ${NSD_OnClick} $CkMigBox OnToggleMig
  ${NSD_OnClick} $CkMigIn OnToggleMig
  ${NSD_OnClick} $CkMigText OnToggleMig
  StrCpy $MigrateSubText ""
  ${If} $PrevFound == 1
    ${If} $PrevLocation != ""
      StrCpy $MigrateSubText "检测到已安装版本 $PrevVersion：$PrevLocation"
    ${Else}
      StrCpy $MigrateSubText "检测到已安装版本 $PrevVersion"
    ${EndIf}
    StrLen $R0 $MigrateSubText
    ${If} $R0 > 96
      StrCpy $MigrateSubText $MigrateSubText 93
      StrCpy $MigrateSubText "$MigrateSubText..."
    ${EndIf}
  ${EndIf}
  !insertmacro MKTEXT 220 308 640 16 ${STY_LE} "$MigrateSubText" $0 $FntSmall ${C_DIM} ${C_CARD}
  StrCpy $R0 ""
  ${If} $FlRunning == 1
    StrCpy $R0 "检测到 FL Studio 正在运行：安装不会结束它，请安装完成后重启 FL 并重新扫描。"
  ${EndIf}
  !insertmacro MKTEXT 220 326 640 16 ${STY_L} "$R0" $FlRunWarn $FntSmall ${C_WARN} ${C_CARD}
  ${If} $DirInvalid == 1
  ${AndIf} $P2ErrorText == ""
    StrCpy $P2ErrorText "安装目录不能是盘符根目录，请输入子目录（例如 D:\VST3\Netmusic）。"
  ${EndIf}
  !insertmacro MKTEXT 204 356 676 18 ${STY_LE} "$P2ErrorText" $P2Error $FntSmall ${C_ERR} ${C_BG}
  !insertmacro MKTEXT 204 378 676 16 ${STY_L} "运行时数据（config.json、cache、logs、updates）固定写入 %LOCALAPPDATA%\NetmusicVST，卸载时保留。" $0 $FntSmall ${C_DIM} ${C_BG}
  ; --- footer ---
  !insertmacro MKFOOTER "安装目录即直接包含 Netmusic.vst3 文件夹的那个目录；/DIR 指定的目录原样使用。"
  !insertmacro MKSECBTN 624 512 100 34 "上一步" $P2BackOut $P2BackIn $FntBtn
  ${NSD_OnClick} $P2BackOut OnP2Back
  ${NSD_OnClick} $P2BackIn OnP2Back
  !insertmacro MKPRIBTN 736 512 144 34 "立即安装  →" $P2Install $FntBtn
  ${NSD_OnClick} $P2Install OnP2Install
  Call FixZOrder
  nsDialogs::Show
FunctionEnd

Function P2Leave
FunctionEnd

Function OnP2Change
  Pop $0
  StrCpy $DirUserEdited 1
FunctionEnd

Function OnP2Browse
  Pop $0
  ${NSD_GetText} $DirEdit $0
  nsDialogs::SelectFolderDialog "选择 Netmusic 安装目录" "$0"
  Pop $0
  ${If} $0 == error
    Return
  ${EndIf}
  StrCpy $DirChosen $0
  ${NSD_SetText} $DirEdit "$0"
  StrCpy $DirUserEdited 1
FunctionEnd

Function OnToggleFl
  Pop $0
  ${If} $DoFlPath == 1
    StrCpy $DoFlPath 0
  ${Else}
    StrCpy $DoFlPath 1
  ${EndIf}
  StrCpy $R0 $CkFlBox
  StrCpy $R1 $CkFlIn
  StrCpy $R2 $DoFlPath
  Call UpdateCheckBox
FunctionEnd

Function OnToggleMig
  Pop $0
  ${If} $MigrateOldEnabled == 1
    StrCpy $MigrateOldEnabled 0
  ${Else}
    StrCpy $MigrateOldEnabled 1
  ${EndIf}
  StrCpy $R0 $CkMigBox
  StrCpy $R1 $CkMigIn
  StrCpy $R2 $MigrateOldEnabled
  Call UpdateCheckBox
FunctionEnd

Function OnP2Back
  Pop $0
  ; wizard Back button id is 3 (NSIS internal child control id)
  SendMessage $HWNDPARENT ${WM_COMMAND} 3 0
FunctionEnd

Function OnP2Install
  Pop $0
  ${NSD_GetText} $DirEdit $R0
  Call TrimSpaces
  StrCpy $R0 $R2
  Call IsDriveRoot
  ${If} $R2 == 1
    StrCpy $P2ErrorText "安装目录不能是盘符根目录，请输入子目录（例如 D:\VST3\Netmusic）。"
    Call RefreshP2Error
    Return
  ${EndIf}
  Call NormalizeDir
  StrCpy $DirChosen $R2
  StrCpy $DirParam $DirChosen
  StrCpy $DirExplicit 1
  StrCpy $DirUserEdited 1
  StrCpy $INSTDIR $DirChosen
  StrCpy $InstallMode $InstallModeSel
  StrCpy $P2ErrorText ""
  Call RefreshP2Error
  ${If} $InstallMode == 1
  ${AndIf} $IsElevated == 0
    Call LaunchElevatedGui
    Return
  ${EndIf}
  ${If} $MigrateOldEnabled == 0
  ${AndIf} $PrevFound == 1
  ${AndIf} $PrevLocation != ""
    StrCpy $R0 $PrevLocation
    Call NormalizeDir
    StrCpy $R5 $R2
    StrCpy $R0 $INSTDIR
    Call NormalizeDir
    ${If} $R5 == $R2
      StrCpy $P2ErrorText "目标目录存在旧版安装。请先卸载旧版，或勾选「自动覆盖升级旧版本」后重试。"
      Call RefreshP2Error
      Return
    ${EndIf}
  ${EndIf}
  StrCpy $0 "event=page2-commit dir=$INSTDIR mode=$InstallMode dofl=$DoFlPath migrate=$MigrateOldEnabled"
  Call LogLine
  SendMessage $HWNDPARENT ${WM_COMMAND} 1 0
FunctionEnd

; ---------------------------------------------------------------------------
; 03 正在写入
; ---------------------------------------------------------------------------
Function P3Create
  StrCpy $CurPage 3
  StrCpy $RailActive 3
  StrCpy $HPage ""
  StrCpy $P3Pct ""
  StrCpy $P3Stage ""
  StrCpy $P3Fill ""
  StrCpy $P3Err ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  Call BuildRail
  !insertmacro MKKICK "STEP 03 / 04"
  !insertmacro MKTEXT 204 44 480 32 ${STY_L} "正在写入" $0 $FntTitle ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 204 100 560 22 ${STY_L} "准备安装…" $P3Stage $FntBody ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 700 40 180 48 ${STY_LCR} "0%" $P3Pct $FntPct ${C_ACCENT} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 136 672 6 "" $P3Track
  SetCtlColors $P3Track ${C_GROOVE} ${C_GROOVE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 136 4 6 "" $P3Fill
  SetCtlColors $P3Fill ${C_ACCENT} ${C_ACCENT}
  !insertmacro MKTEXT 204 176 44 20 ${STY_L} "[--]" $P3Tag1 $FntSmall ${C_DIM} ${C_BG}
  !insertmacro MKTEXT 252 174 624 22 ${STY_L} "清理旧版与历史残留" $P3Text1 $FntBody ${C_SUB} ${C_BG}
  !insertmacro MKTEXT 204 212 44 20 ${STY_L} "[--]" $P3Tag2 $FntSmall ${C_DIM} ${C_BG}
  !insertmacro MKTEXT 252 210 624 22 ${STY_L} "写入插件、运行库、模型与许可" $P3Text2 $FntBody ${C_SUB} ${C_BG}
  !insertmacro MKTEXT 204 248 44 20 ${STY_L} "[--]" $P3Tag3 $FntSmall ${C_DIM} ${C_BG}
  !insertmacro MKTEXT 252 246 624 22 ${STY_L} "写入卸载信息与元数据" $P3Text3 $FntBody ${C_SUB} ${C_BG}
  !insertmacro MKTEXT 204 284 44 20 ${STY_L} "[--]" $P3Tag4 $FntSmall ${C_DIM} ${C_BG}
  !insertmacro MKTEXT 252 282 624 22 ${STY_L} "登记 FL Studio VST3 搜索路径" $P3Text4 $FntBody ${C_SUB} ${C_BG}
  !insertmacro MKTEXT 204 330 676 40 ${STY_L} "" $P3Err $FntSmall ${C_ERR} ${C_BG}
  !insertmacro MKFOOTER "安装过程中请不要关闭窗口；写入完成后会自动进入安装完成页。"
  !insertmacro MKPRIBTN 764 512 116 34 "请稍候…" $P3Close $FntBtn
  System::Call 'user32::ShowWindow(p $P3Close, i 0)'
  StrCpy $StageText ""
  StrCpy $P3Started 0
  ${NSD_CreateTimer} P3Tick 90
  Call FixZOrder
  nsDialogs::Show
FunctionEnd

Function P3Tick
  ${If} $P3Started == 1
    Return
  ${EndIf}
  StrCpy $P3Started 1
  ${NSD_KillTimer} P3Tick
  Call DoInstall
  ${If} $InstallFailed == 1
    ${If} $P3Err != ""
      ${NSD_SetText} $P3Err "$InstallErrText"
    ${EndIf}
  ${EndIf}
  SendMessage $HWNDPARENT ${WM_COMMAND} 1 0
FunctionEnd

Function P3Leave
  ${NSD_KillTimer} P3Tick
FunctionEnd

; ---------------------------------------------------------------------------
; 04 安装完成
; ---------------------------------------------------------------------------
Function P4Create
  StrCpy $CurPage 4
  StrCpy $RailActive 4
  StrCpy $HPage ""
  StrCpy $P4CkBox ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  Call BuildRail
  ${If} $InstallFailed == 1
    !insertmacro MKKICK "STEP 04 / 04"
    !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 48 12 12 "" $P4Led
    SetCtlColors $P4Led ${C_ERR} ${C_ERR}
    !insertmacro MKTEXT 226 42 620 32 ${STY_L} "安装未完成" $P4Title $FntTitle ${C_TEXT} ${C_BG}
    !insertmacro MKTEXT 204 92 676 44 ${STY_L} "$InstallErrText" $P4Sub $FntBody ${C_ERR} ${C_BG}
    !insertmacro MKTEXT 204 148 676 60 ${STY_L} "未写入的载荷不会残留；若目录中存在旧版，请先处理占用文件或权限问题后重新运行安装程序。可在 %LOCALAPPDATA%\NetmusicVST 中查看运行日志。" $0 $FntSmall ${C_SUB} ${C_BG}
    !insertmacro MKFOOTER "安装失败：请关闭占用文件的程序（例如 FL Studio）后重试。"
    !insertmacro MKPRIBTN 764 512 116 34 "关闭" $P4Finish $FntBtn
    ${NSD_OnClick} $P4Finish OnP4CloseError
  Call FixZOrder
    nsDialogs::Show
    Return
  ${EndIf}
  !insertmacro MKKICK "STEP 04 / 04"
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 48 12 12 "" $P4Led
  SetCtlColors $P4Led ${C_OK} ${C_OK}
  !insertmacro MKTEXT 226 42 620 32 ${STY_L} "安装完成" $P4Title $FntTitle ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 204 88 676 20 ${STY_LE} "Netmusic VST3 v${T_APP_VERSION} 已安装完成，重新扫描后即可在 FL Studio 中使用。" $P4Sub $FntBody ${C_SUB} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 120 676 164 "" $0
  SetCtlColors $0 ${C_CARD} ${C_CARD}
  !insertmacro MKTEXT 220 136 120 18 ${STY_L} "安装目录" $0 $FntSmall ${C_DIM} ${C_CARD}
  !insertmacro MKTEXT 344 134 520 22 ${STY_LE} "$INSTDIR" $P4ValDir $FntBody ${C_TEXT} ${C_CARD}
  StrCpy $R0 "未开启（/NOFLPATH=1 或已取消勾选）"
  ${If} $FlFinalMode != 0
    StrCpy $R0 "$FlResultText（槽位 $FlFinalSlot · plugclass=7）"
  ${EndIf}
  !insertmacro MKTEXT 220 166 120 18 ${STY_L} "FL 搜索路径" $0 $FntSmall ${C_DIM} ${C_CARD}
  !insertmacro MKTEXT 344 164 520 22 ${STY_LE} "$R0" $P4ValFl $FntBody ${C_TEXT} ${C_CARD}
  !insertmacro MKTEXT 220 196 120 18 ${STY_L} "旧版本处理" $0 $FntSmall ${C_DIM} ${C_CARD}
  !insertmacro MKTEXT 344 194 520 22 ${STY_LE} "$OldResultText" $P4ValOld $FntBody ${C_TEXT} ${C_CARD}
  !insertmacro MKTEXT 220 226 120 18 ${STY_L} "运行时数据" $0 $FntSmall ${C_DIM} ${C_CARD}
  !insertmacro MKTEXT 344 224 520 22 ${STY_LE} "%LOCALAPPDATA%\NetmusicVST（配置、缓存与日志，卸载时保留）" $P4ValData $FntBody ${C_TEXT} ${C_CARD}
  !insertmacro MKTEXT 220 256 648 18 ${STY_LE} "卸载入口：Windows「设置 → 应用 → 安装的应用」中的 Netmusic VST3，或安装目录下的 Uninstall.exe。" $0 $FntSmall ${C_DIM} ${C_CARD}
  ; optional "launch FL Studio" checkbox (only when FL is detected)
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 298 676 48 "" $0
  SetCtlColors $0 ${C_CARD} ${C_CARD}
  !insertmacro MKCHECK 220 313 "完成后启动 FL Studio" 400 $P4CkBox $P4CkIn $P4CkText $FntBody
  StrCpy $LaunchFlAfter 0
  ${If} $FlDetected == 1
    StrCpy $R0 $P4CkBox
    StrCpy $R1 $P4CkIn
    StrCpy $R2 0
    Call UpdateCheckBox
    ${NSD_OnClick} $P4CkBox OnToggleRunFl
    ${NSD_OnClick} $P4CkIn OnToggleRunFl
    ${NSD_OnClick} $P4CkText OnToggleRunFl
  ${Else}
    SetCtlColors $P4CkBox ${C_STRONG} ${C_STRONG}
    SetCtlColors $P4CkIn ${C_DIM} ${C_GROOVE}
    SetCtlColors $P4CkText ${C_DIM} ${C_CARD}
    ${NSD_SetText} $P4CkText "完成后启动 FL Studio（未检测到 FL Studio）"
  ${EndIf}
  !insertmacro MKFOOTER "感谢使用 Netmusic VST3；如需卸载，可在「应用和功能」中运行卸载程序。"
  !insertmacro MKSECBTN 612 512 136 34 "打开安装目录" $P4OpenOut $P4OpenIn $FntBtn
  ${NSD_OnClick} $P4OpenOut OnP4OpenDir
  ${NSD_OnClick} $P4OpenIn OnP4OpenDir
  !insertmacro MKPRIBTN 760 512 120 34 "完成" $P4Finish $FntBtn
  ${NSD_OnClick} $P4Finish OnP4Finish
  Call FixZOrder
  nsDialogs::Show
FunctionEnd

Function P4Leave
FunctionEnd

Function OnToggleRunFl
  Pop $0
  ${If} $LaunchFlAfter == 1
    StrCpy $LaunchFlAfter 0
  ${Else}
    StrCpy $LaunchFlAfter 1
  ${EndIf}
  StrCpy $R0 $P4CkBox
  StrCpy $R1 $P4CkIn
  StrCpy $R2 $LaunchFlAfter
  Call UpdateCheckBox
FunctionEnd

Function OnP4OpenDir
  Pop $0
  ExecShell "open" "$INSTDIR"
FunctionEnd

Function OnP4Finish
  Pop $0
  ${If} $LaunchFlAfter == 1
  ${AndIf} $FlDetected == 1
  ${AndIf} $FlExe != ""
    ${If} ${FileExists} "$FlExe"
      ExecShell "open" "$FlExe"
    ${EndIf}
  ${EndIf}
  StrCpy $0 "event=finish-click launchfl=$LaunchFlAfter"
  Call LogLine
  SendMessage $HWNDPARENT ${WM_COMMAND} 1 0
FunctionEnd

Function OnP4CloseError
  Pop $0
  StrCpy $0 "event=close-error exitcode=5"
  Call LogLine
  SetErrorLevel 5
  SendMessage $HWNDPARENT ${WM_CLOSE} 0 0
FunctionEnd

; ---------------------------------------------------------------------------
; Rail navigation (only 02 -> 01 goes back; forward is driven by the wizard flow)
; ---------------------------------------------------------------------------
Function OnRail1
  Pop $0
  ${If} $CurPage == 2
    SendMessage $HWNDPARENT ${WM_COMMAND} 3 0
  ${EndIf}
FunctionEnd

Function OnRail2
  Pop $0
FunctionEnd

Function OnRail3
  Pop $0
FunctionEnd

Function OnRail4
  Pop $0
FunctionEnd

; ---------------------------------------------------------------------------
; Installer section: silent installs run the same DoInstall as the GUI timer page.
; In GUI mode DoInstall already ran on page 03, so the section is a no-op.
; ---------------------------------------------------------------------------
Section "Netmusic"
  ${If} ${Silent}
    Call DoInstall
    ${If} $InstallFailed == 1
      SetErrorLevel 5
    ${ElseIf} $FinalExitCode != 0
      SetErrorLevel $FinalExitCode
    ${EndIf}
  ${EndIf}
SectionEnd

; ---------------------------------------------------------------------------
; Uninstaller: shared helpers (un. prefix), pages 01 confirm / 02 progress / 03 done
; ---------------------------------------------------------------------------
!insertmacro GEN_HELPERS "un."
!insertmacro GEN_FIXOUTER "un."
!insertmacro GEN_FIXZORDER "un."
!insertmacro GEN_MKFONTS "un."
!insertmacro GEN_BUILDRAIL "un."
!insertmacro GEN_GUIINIT "un."

UninstPage custom un.U1Create un.U1Leave
UninstPage custom un.U2Create un.U2Leave
UninstPage custom un.U3Create un.U3Leave

Function un.onInit
  SetRegView 64
  Call un.ParseCmdLine
  Call un.ValidateParams
  StrCpy $RailUninst 1
  StrCpy $CurPage 0
  StrCpy $RailActive 0
  StrCpy $LogBomDone 0
  StrCpy $HPage ""
  StrCpy $U1Confirm ""
  StrCpy $U2Fill ""
  StrCpy $U2Pct ""
  StrCpy $U3Finish ""
  StrCpy $FlMode 0
  StrCpy $FlSlot ""
  StrCpy $FlTargetPath ""
  StrCpy $FlOrigPlug 0
  StrCpy $FlOrigSel 0
  StrCpy $FlCountChanged 0
  StrCpy $FlOrigCount 0
  StrCpy $FlNewCount 0
  StrCpy $FlOrigCountMissing 0
  StrCpy $FlListKey ""
  StrCpy $FlSlotKey ""
  StrCpy $UninstallKey "${UNINSTALL_KEY_BASE}\$CurrentName"
  ; Which hive holds this uninstall entry: sandbox is always HKCU, /ALLUSERS and
  ; /CURRENTUSER are explicit, otherwise compare InstallLocation with $INSTDIR.
  StrCpy $UseHklm 0
  ${If} $Sandbox == 1
    StrCpy $UseHklm 0
  ${ElseIf} $ModeExplicit == 2
    StrCpy $UseHklm 1
  ${ElseIf} $ModeExplicit == 1
    StrCpy $UseHklm 0
  ${Else}
    StrCpy $R0 $INSTDIR
    Call un.NormalizeDir
    StrCpy $R5 $R2
    StrCpy $R6 ""
    StrCpy $R7 ""
    ReadRegStr $R0 HKCU "$UninstallKey" "InstallLocation"
    ${If} $R0 != ""
      Call un.NormalizeDir
      StrCpy $R6 $R2
    ${EndIf}
    ReadRegStr $R0 HKLM "$UninstallKey" "InstallLocation"
    ${If} $R0 != ""
      Call un.NormalizeDir
      StrCpy $R7 $R2
    ${EndIf}
    ${If} $R7 != ""
    ${AndIf} $R7 == $R5
    ${AndIf} $R6 != $R5
      StrCpy $UseHklm 1
    ${ElseIf} $R6 != ""
      StrCpy $UseHklm 0
    ${ElseIf} $R7 != ""
      StrCpy $UseHklm 1
    ${Else}
      StrCpy $UseHklm 0
    ${EndIf}
  ${EndIf}
  ; Trust InstallLocation from the uninstall entry over $EXEDIR / _?= when present.
  StrCpy $R0 ""
  !insertmacro READ_UNINSTALL_VAL "InstallLocation" $R0
  ${If} $R0 != ""
    Call un.NormalizeDir
    StrCpy $INSTDIR $R2
  ${Else}
    StrCpy $R0 $INSTDIR
    Call un.NormalizeDir
    StrCpy $INSTDIR $R2
  ${EndIf}
  InitPluginsDir
  SetOutPath $PLUGINSDIR
  File "${T_ASSETS_DIR}\rail-vinyl.bmp"
  SetOutPath $TEMP
  ; FL rollback metadata recorded by the installer under this uninstall key.
  StrCpy $R0 ""
  !insertmacro READ_UNINSTALL_VAL "NetmusicFlRegKey" $R0
  ${If} $R0 != ""
    StrCpy $FlBaseKey $R0
  ${EndIf}
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlMode" $FlMode
  IfErrors 0 +2
    StrCpy $FlMode 0
  !insertmacro READ_UNINSTALL_VAL "NetmusicFlSubkey" $FlSlot
  !insertmacro READ_UNINSTALL_VAL "NetmusicFlPath" $FlTargetPath
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlOrigPlugclass" $FlOrigPlug
  IfErrors 0 +2
    StrCpy $FlOrigPlug 0
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlOrigSelected" $FlOrigSel
  IfErrors 0 +2
    StrCpy $FlOrigSel 0
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlCountChanged" $FlCountChanged
  IfErrors 0 +2
    StrCpy $FlCountChanged 0
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlOrigCount" $FlOrigCount
  IfErrors 0 +2
    StrCpy $FlOrigCount 0
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlNewCount" $FlNewCount
  IfErrors 0 +2
    StrCpy $FlNewCount 0
  ClearErrors
  !insertmacro READ_UNINSTALL_DWORD "NetmusicFlOrigCountMissing" $FlOrigCountMissing
  IfErrors 0 +2
    StrCpy $FlOrigCountMissing 0
  StrCpy $0 "event=uninit dir=$INSTDIR key=$UninstallKey hive=$UseHklm sandbox=$Sandbox flmode=$FlMode flslot=$FlSlot"
  Call un.LogLine
FunctionEnd

Function un.onGUIInit
  Call un.InitGuiCommon
FunctionEnd

; ---------------------------------------------------------------------------
; Uninstaller work: FL rollback -> payload delete -> empty dirs -> uninstall key
; ---------------------------------------------------------------------------
Function un.UiSetUnProgress
  ; $0 = pct, $1 = stage text
  StrCpy $U2StageText $1
  ${If} $HPage == ""
    Return
  ${EndIf}
  ${If} $U2Fill != ""
    IntOp $R2 672 * $Dpi
    IntOp $R2 $R2 / 96
    IntOp $R3 $R2 * $0
    IntOp $R3 $R3 / 100
    ${If} $R3 < 4
      StrCpy $R3 4
    ${EndIf}
    IntOp $R4 6 * $Dpi
    IntOp $R4 $R4 / 96
    System::Call 'user32::SetWindowPos(p $U2Fill, p 0, i 0, i 0, i $R3, i $R4, i 0x0016)'
  ${EndIf}
  ${If} $U2Pct != ""
    StrCpy $R1 "$0%"
    ${NSD_SetText} $U2Pct $R1
  ${EndIf}
  ${If} $U2Stage != ""
    ${NSD_SetText} $U2Stage $1
  ${EndIf}
  System::Call 'user32::RedrawWindow(p $HPage, p 0, p 0, i 0x0185)'
FunctionEnd

Function un.DoFlRollback
  ${If} $FlMode == 0
    StrCpy $0 "event=fl-rollback skipped mode=0"
    Call un.LogLine
    Return
  ${EndIf}
  ${If} $FlSlot == ""
  ${OrIf} $FlTargetPath == ""
  ${OrIf} $FlBaseKey == ""
    StrCpy $0 "event=fl-rollback skipped missing-meta"
    Call un.LogLine
    Return
  ${EndIf}
  StrCpy $FlListKey "$FlBaseKey\List"
  StrCpy $FlSlotKey "$FlListKey\$FlSlot"
  ReadRegStr $R5 HKCU "$FlSlotKey" "path"
  ${If} $R5 == ""
    StrCpy $0 "event=fl-rollback skipped slot-empty slot=$FlSlot"
    Call un.LogLine
    Return
  ${EndIf}
  StrCpy $R0 $R5
  Call un.EnsureTrailSlash
  StrCpy $R5 $R0
  StrCpy $R0 $FlTargetPath
  Call un.EnsureTrailSlash
  StrCpy $R6 $R0
  ${If} $R5 != $R6
    StrCpy $0 "event=fl-rollback skipped path-changed slot=$FlSlot"
    Call un.LogLine
    Return
  ${EndIf}
  ${If} $FlMode == 3
    WriteRegDWORD HKCU "$FlSlotKey" "plugclass" $FlOrigPlug
    WriteRegDWORD HKCU "$FlSlotKey" "selected" $FlOrigSel
  ${Else}
    WriteRegStr HKCU "$FlSlotKey" "path" ""
    WriteRegDWORD HKCU "$FlSlotKey" "custom" 1
    WriteRegDWORD HKCU "$FlSlotKey" "plugclass" $FlOrigPlug
    WriteRegDWORD HKCU "$FlSlotKey" "selected" $FlOrigSel
    ${If} $FlMode == 1
    ${AndIf} $FlCountChanged == 1
      ClearErrors
      ReadRegDWORD $R7 HKCU "$FlListKey" "Count"
      IfErrors 0 +2
        StrCpy $R7 -1
      ${If} $R7 == $FlNewCount
        ${If} $FlOrigCountMissing == 1
          DeleteRegValue HKCU "$FlListKey" "Count"
        ${Else}
          WriteRegDWORD HKCU "$FlListKey" "Count" $FlOrigCount
        ${EndIf}
      ${EndIf}
    ${EndIf}
  ${EndIf}
  StrCpy $0 "event=fl-rollback done mode=$FlMode slot=$FlSlot path=$R6"
  Call un.LogLine
FunctionEnd

Function un.DoUninstall
  StrCpy $0 "event=uninstall-start dir=$INSTDIR"
  Call un.LogLine
  StrCpy $0 10
  StrCpy $1 "回滚 FL Studio 搜索路径…"
  Call un.UiSetUnProgress
  Call un.DoFlRollback
  StrCpy $0 30
  StrCpy $1 "删除已安装的程序文件…"
  Call un.UiSetUnProgress
  !insertmacro UNINSTALL_DELETE_BODY
  !insertmacro PRE_CLEANUP_BODY
  Delete "$INSTDIR\Uninstall.exe"
  StrCpy $0 70
  StrCpy $1 "清理已空的目录…"
  Call un.UiSetUnProgress
  RMDir "$INSTDIR\Netmusic.vst3\Contents\Resources\licenses"
  RMDir "$INSTDIR\Netmusic.vst3\Contents\Resources"
  RMDir "$INSTDIR\Netmusic.vst3\Contents\x86_64-win"
  RMDir "$INSTDIR\Netmusic.vst3\Contents"
  RMDir "$INSTDIR\Netmusic.vst3"
  RMDir "$INSTDIR"
  StrCpy $0 90
  StrCpy $1 "删除卸载注册项…"
  Call un.UiSetUnProgress
  !insertmacro DELETE_UNINSTALL_KEY
  StrCpy $0 100
  StrCpy $1 "卸载完成"
  Call un.UiSetUnProgress
  StrCpy $0 "event=uninstall-done dir=$INSTDIR"
  Call un.LogLine
FunctionEnd

; ---------------------------------------------------------------------------
; Uninstaller page 01: confirm
; ---------------------------------------------------------------------------
Function un.U1Create
  StrCpy $CurPage 1
  StrCpy $RailActive 1
  StrCpy $HPage ""
  StrCpy $U1Confirm ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  Call un.BuildRail
  !insertmacro MKKICK "UNINSTALL / 01"
  !insertmacro MKTEXT 204 44 600 32 ${STY_L} "卸载 Netmusic VST3" $U1Title $FntTitle ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 204 86 676 36 ${STY_L} "将移除以下安装目录中的程序文件，并回滚本安装登记的 FL Studio 搜索路径；随后可从「应用和功能」列表中移除本程序。" $U1Sub $FntBody ${C_SUB} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 130 676 46 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 205 131 674 44 "" $0
  SetCtlColors $0 ${C_GROOVE} ${C_GROOVE}
  !insertmacro MKTEXT 220 142 640 22 ${STY_LE} "$INSTDIR" $U1Dir $FntBody ${C_TEXT} ${C_GROOVE}
  !insertmacro MKTEXT 204 192 676 64 ${STY_L} "您的设置、网易云登录状态（config.json）、缓存（cache）、日志（logs）与更新下载缓存（updates）都保存在 %LOCALAPPDATA%\NetmusicVST，卸载不会删除它们；安装目录中您自己添加的文件与子目录也会保留。" $U1Note $FntBody ${C_SUB} ${C_BG}
  !insertmacro MKFOOTER "卸载只删除本安装写入的文件，不会删除用户数据目录。"
  !insertmacro MKSECBTN 620 512 124 34 "取消" $U1CancelOut $U1CancelIn $FntBtn
  ${NSD_OnClick} $U1CancelOut un.OnU1Cancel
  ${NSD_OnClick} $U1CancelIn un.OnU1Cancel
  !insertmacro MKPRIBTN 756 512 124 34 "确认卸载" $U1Confirm $FntBtn
  ${NSD_OnClick} $U1Confirm un.OnU1Confirm
  Call un.FixZOrder
  nsDialogs::Show
FunctionEnd

Function un.U1Leave
FunctionEnd

Function un.OnU1Confirm
  Pop $0
  SendMessage $HWNDPARENT ${WM_COMMAND} 1 0
FunctionEnd

Function un.OnU1Cancel
  Pop $0
  StrCpy $0 "event=uninstall-cancelled"
  Call un.LogLine
  SetErrorLevel 1223
  SendMessage $HWNDPARENT ${WM_CLOSE} 0 0
FunctionEnd

; ---------------------------------------------------------------------------
; Uninstaller page 02: progress
; ---------------------------------------------------------------------------
Function un.U2Create
  StrCpy $CurPage 2
  StrCpy $RailActive 2
  StrCpy $HPage ""
  StrCpy $U2Fill ""
  StrCpy $U2Pct ""
  StrCpy $U2StageText ""
  StrCpy $U2Stage ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  Call un.BuildRail
  !insertmacro MKKICK "UNINSTALL / 02"
  !insertmacro MKTEXT 204 44 480 32 ${STY_L} "正在移除" $0 $FntTitle ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 204 100 560 22 ${STY_L} "准备卸载…" $U2Stage $FntBody ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 700 40 180 48 ${STY_LCR} "0%" $U2Pct $FntPct ${C_ACCENT} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 136 672 6 "" $0
  SetCtlColors $0 ${C_GROOVE} ${C_GROOVE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 136 4 6 "" $U2Fill
  SetCtlColors $U2Fill ${C_ACCENT} ${C_ACCENT}
  !insertmacro MKTEXT 204 176 676 40 ${STY_L} "正在删除程序文件并回滚搜索路径，请不要关闭窗口；完成后会自动进入卸载完成页。" $0 $FntSmall ${C_SUB} ${C_BG}
  !insertmacro MKFOOTER "卸载完成后即可安全删除安装目录中剩余的空白文件夹。"
  StrCpy $P3Started 0
  ${NSD_CreateTimer} un.U2Tick 90
  Call un.FixZOrder
  nsDialogs::Show
FunctionEnd

Function un.U2Tick
  ${If} $P3Started == 1
    Return
  ${EndIf}
  StrCpy $P3Started 1
  ${NSD_KillTimer} un.U2Tick
  Call un.DoUninstall
  SendMessage $HWNDPARENT ${WM_COMMAND} 1 0
FunctionEnd

Function un.U2Leave
  ${NSD_KillTimer} un.U2Tick
FunctionEnd

; ---------------------------------------------------------------------------
; Uninstaller page 03: done
; ---------------------------------------------------------------------------
Function un.U3Create
  StrCpy $CurPage 3
  StrCpy $RailActive 3
  StrCpy $HPage ""
  StrCpy $U3Finish ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  Call un.BuildRail
  !insertmacro MKKICK "UNINSTALL / 03"
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 48 12 12 "" $0
  SetCtlColors $0 ${C_OK} ${C_OK}
  !insertmacro MKTEXT 226 42 620 32 ${STY_L} "卸载完成" $U3Title $FntTitle ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 204 92 676 40 ${STY_L} "已移除 Netmusic VST3 的程序文件，并回滚本安装登记的 FL Studio 搜索路径；卸载项已从系统中移除。" $U3Sub $FntBody ${C_SUB} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 144 676 96 "" $0
  SetCtlColors $0 ${C_CARD} ${C_CARD}
  !insertmacro MKTEXT 220 160 640 20 ${STY_L} "已保留的数据" $0 $FntCard ${C_TEXT} ${C_CARD}
  !insertmacro MKTEXT 220 186 640 40 ${STY_L} "%LOCALAPPDATA%\NetmusicVST 中的 config.json（含网易云登录状态）、cache、logs 与 updates 下载缓存，以及安装目录中您自己添加的文件。" $0 $FntSmall ${C_SUB} ${C_CARD}
  !insertmacro MKFOOTER "如需彻底清理，可在确认不再需要后手动删除 %LOCALAPPDATA%\NetmusicVST。"
  !insertmacro MKPRIBTN 764 512 116 34 "完成" $U3Finish $FntBtn
  ${NSD_OnClick} $U3Finish un.OnU3Finish
  Call un.FixZOrder
  nsDialogs::Show
FunctionEnd

Function un.U3Leave
FunctionEnd

Function un.OnU3Finish
  Pop $0
  SendMessage $HWNDPARENT ${WM_COMMAND} 1 0
FunctionEnd

; ---------------------------------------------------------------------------
; Uninstaller section: silent uninstalls run the same work as the GUI timer page.
; ---------------------------------------------------------------------------
Function un.OnRail1
  Pop $0
FunctionEnd

Function un.OnRail2
  Pop $0
FunctionEnd

Function un.OnRail3
  Pop $0
FunctionEnd

Function un.OnRail4
  Pop $0
FunctionEnd

Section "Uninstall"
  ${If} ${Silent}
    Call un.DoUninstall
  ${EndIf}
SectionEnd