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
!pragma warning disable 6001
!pragma warning disable 6010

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
!define C_SELCARD  0x00181517
!define C_DIV2     0x00242428
!define C_LINE2    0x00242428

; Static control styles: WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS|SS_NOTIFY|SS_NOPREFIX plus extras
; (SS_CENTERIMAGE 0x200 = vertical centering for single-line statics, SS_PATHELLIPSIS 0x8000)
!define STY_L      0x54000180
!define STY_LC     0x54000381
!define STY_LE     0x54004180
!define STY_LCR    0x54000382
!define STY_LCRP   0x54008382
!define STY_LM     0x54000380
!define STY_LME    0x54004380
!define STY_BMP    0x5400010E
!define STY_EDIT   0x54010080
!define STY_EDITNB 0x54010000
!define STY_MLEDIT 0x541110C4
!define STY_INFO   0x54200844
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
Var FntH18
Var FntBold12
Var FntBold13
Var FntSmall11
Var FntBtn12B
Var FntBtn12S
Var FntCk
Var FntCns11
Var FntCns12
Var FntCns11B
Var FntCns14
Var FntPct36
Var FntErr10
Var TopX
Var DragActive
Var DragOffX
Var DragOffY
Var ModeTagOut
Var ModeTag
Var ModeTagText
Var FootNote
Var CAIn
Var CATitle
Var CADesc
Var CATag
Var CARadioIn
Var CBIn
Var CBTag
Var CBRadioIn
Var P2ModeBtnOut
Var P2ModeBtnIn
Var P3Note1
Var P3Note2
Var P3Note3
Var P3Note4
Var P4Ready
Var P4CkRow
Var CBTitle
Var RailBase
Var DispPct
Var TransLock
Var TransStep
Var VinCtl
Var VinFrames
Var VinIdx
Var VinBuf
Var VinW
Var TransOff
Var PriBtns
Var HoverBtn
Var CBDesc
; --- Issue #28: uninstall permissions, Start Menu entry, optional data cleanup ---
Var SmDirArg
Var DataDirArg
Var NoShortcutsArg
Var CleanUserData
Var DryRunFile
Var SimFlags
Var SmDir
Var SmPath
Var DataDirMeta
Var DataDirClean
Var CleanDataDone
Var U1LockNote
Var U1RetryOut
Var U1RetryIn
Var UnCkBox
Var UnCkIn
Var UnCkText
Var UnCkRow
Var UnShouldElev
Var UnElevParams
Var UnElevExe
Var UnElevRc
Var EvUseHklm
Var EvIsElevated
Var EvSandbox
Var EvChild
Var EvDirWritable
Var U3Accent
Var U3Status
Var U3Head
Var U3SubText
Var U3CardKey
Var U3CardValText
Var U3CardBody
Var U3FootText
Var U3Led
Var U3StatusCtl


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

; --- baseline-anchored single-line label -------------------------------------
; nsDialogs centres single-line statics inside their client rect, so two labels
; with different font cell heights only line up when their rects are derived
; from the same baseline. FNTMETRICS reads tmHeight/tmAscent from the real font
; handle (device px, any DPI); MKTEXTB places the label so that its text
; baseline lands exactly on ${by} DIP with a font-independent padding 2*K
; (K = 6 DIP) so the vertical-centring offset is identical for both fonts.
; Only $R5..$R9 are touched (callers may pass $R0..$R4 in ${text}).
!macro FNTMETRICS font
  ; out: $R8 = tmHeight, $R9 = tmAscent (device px)
  System::Call 'gdi32::CreateCompatibleDC(p 0) p .R5'
  System::Call 'gdi32::SelectObject(p $R5, p ${font}) p .R6'
  System::Alloc 64
  Pop $R7
  System::Call 'gdi32::GetTextMetricsW(p $R5, p $R7) i .R8'
  System::Call '*$R7(i .R8, i .R9)'
  System::Call 'gdi32::SelectObject(p $R5, p $R6) p .R6'
  System::Call 'gdi32::DeleteDC(p $R5) p .R5'
  System::Free $R7
!macroend

!macro MKTEXTB x by w style text out font fg bg
  !insertmacro FNTMETRICS ${font}
  IntOp $R5 6 * $Dpi
  IntOp $R5 $R5 / 96
  IntOp $R6 ${by} * $Dpi
  IntOp $R6 $R6 / 96
  IntOp $R6 $R6 - $R5
  IntOp $R6 $R6 - $R9
  IntOp $R8 $R8 + $R5
  IntOp $R8 $R8 + $R5
  IntOp $R7 ${x} * $Dpi
  IntOp $R7 $R7 / 96
  IntOp $R5 ${w} * $Dpi
  IntOp $R5 $R5 / 96
  nsDialogs::CreateControl STATIC ${style} ${EX_NONE} $R7 $R6 $R5 $R8 "${text}"
  Pop ${out}
  SetCtlColors ${out} ${fg} ${bg}
  SendMessage ${out} ${WM_SETFONT} ${font} 1
!macroend

; primary button: accent fill, white label; registers its HWND in $PriBtns so the
; 30 ms top-bar poll can give it a hover colour without any extra timer
!macro MKPRIBTN x y w h text out font
  !insertmacro DipCreate ${STY_LC} ${EX_NONE} ${x} ${y} ${w} ${h} "${text}" ${out}
  SetCtlColors ${out} ${C_WHITE} ${C_ACCENT}
  SendMessage ${out} ${WM_SETFONT} ${font} 1
  ${If} $PriBtns == ""
    StrCpy $PriBtns "${out}"
  ${Else}
    StrCpy $PriBtns "$PriBtns ${out}"
  ${EndIf}
!macroend

; drop the page's primary-button list + hover state (called on create and on leave)
!macro CLRPRIBTN
  StrCpy $PriBtns ""
  StrCpy $HoverBtn ""
!macroend

!macro MKDISBTN x y w h text out font
  !insertmacro DipCreate ${STY_LC} ${EX_NONE} ${x} ${y} ${w} ${h} "${text}" ${out}
  SetCtlColors ${out} ${C_SUB} ${C_LINE}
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

; self-drawn checkbox: 15x15 box at (x,y), vertically centered text label at (x+24, y-1, w, 17)
!macro MKCHECK x y text w outBox outInner outText font
  IntOp $R0 ${x} * $Dpi
  IntOp $R0 $R0 / 96
  IntOp $R1 ${y} * $Dpi
  IntOp $R1 $R1 / 96
  IntOp $R2 15 * $Dpi
  IntOp $R2 $R2 / 96
  nsDialogs::CreateControl STATIC ${STY_L} ${EX_NONE} $R0 $R1 $R2 $R2 ""
  Pop ${outBox}
  SetCtlColors ${outBox} ${C_STRONG} ${C_STRONG}
  IntOp $R3 1 * $Dpi
  IntOp $R3 $R3 / 96
  IntOp $R4 $R0 + $R3
  IntOp $R5 $R1 + $R3
  IntOp $R6 $R2 - $R3
  IntOp $R6 $R6 - $R3
  nsDialogs::CreateControl STATIC ${STY_L} ${EX_NONE} $R4 $R5 $R6 $R6 ""
  Pop ${outInner}
  SetCtlColors ${outInner} ${C_WHITE} ${C_GROOVE}
  SendMessage ${outInner} ${WM_SETFONT} $FntCk 1
  IntOp $R7 24 * $Dpi
  IntOp $R7 $R7 / 96
  IntOp $R4 $R0 + $R7
  IntOp $R7 ${w} * $Dpi
  IntOp $R7 $R7 / 96
  IntOp $R5 $R1 - $R3
  IntOp $R8 17 * $Dpi
  IntOp $R8 $R8 / 96
  nsDialogs::CreateControl STATIC ${STY_LME} ${EX_NONE} $R4 $R5 $R7 $R8 "${text}"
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

; footer panel x=1 y=444 w=818 h=54 (#121214) with 1px top divider (#2A2A2E)
!macro MKFOOT note outNote
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 1 444 818 1 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 1 445 818 53 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_RAIL}
  !insertmacro MKTEXT 23 462 560 18 ${STY_LM} "${note}" ${outNote} $FntSmall11 ${C_DIM} ${C_RAIL}
!macroend

!macro MKKICK kick
  !insertmacro MKTEXT 203 62 320 16 ${STY_LM} "${kick}" $0 $FntCns11 ${C_DIM} ${C_BG}
!macroend

; right-aligned bordered MODE tag x=674 y=59 w=123 h=23 (label text from $ModeTagText)
!macro MKMODETAG
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 674 59 123 23 "" $ModeTagOut
  SetCtlColors $ModeTagOut ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 675 60 121 21 "" $0
  SetCtlColors $0 ${C_SUB} ${C_CARD}
  !insertmacro MKTEXT 681 60 110 21 ${STY_LM} "$ModeTagText" $ModeTag $FntCns11 ${C_SUB} ${C_CARD}
!macroend

; frameless top bar: 1px outer client frame (#2A2A2E) + 38px bar (#121214) + close hit area
!macro MKTOPBAR P sub
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 0 0 820 1 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 0 498 820 1 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 0 0 1 499 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 819 0 1 499 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 1 1 818 38 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_RAIL}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 1 38 818 1 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 15 12 3 14 "" $0
  SetCtlColors $0 ${C_ACCENT} ${C_ACCENT}
  ; all four bar labels are anchored on one shared baseline (by = 23 DIP) instead of
  ; each centring its own font box, so 12px/700, 12px/400, 11px and the 14px Consolas
  ; close glyph sit on the same line at 100% / 125% / 150% DPI
  !insertmacro MKTEXTB 27 23 80 ${STY_LM} "NETMUSIC" $0 $FntBold12 ${C_TEXT} ${C_RAIL}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 110 13 1 12 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro MKTEXTB 120 23 70 ${STY_LM} "${sub}" $0 $FntSmall ${C_SUB} ${C_RAIL}
  !insertmacro MKTEXTB 705 23 75 ${STY_LM} "VST3 // ${T_APP_VERSION}" $0 $FntSmall11 ${C_DIM} ${C_RAIL}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 776 1 43 38 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_RAIL}
  ${NSD_OnClick} $0 ${P}OnTbClose
  !insertmacro MKTEXTB 790 23 18 ${STY_LC} "×" $TopX $FntCns14 ${C_DIM} ${C_RAIL}
  ${NSD_OnClick} $TopX ${P}OnTbClose
!macroend

!macro MKDRAG P
  ${NSD_CreateTimer} ${P}TopDragTick 30
!macroend

; rail step row: 35 DIP tall at ${y}; the shared text baseline sits 22 DIP below
; the row top (measured: Consolas 11px digits and YaHei UI 12px both rest on the
; same baseline there). Both labels are baseline-anchored via MKTEXTB so the
; digits and the CJK label stay aligned at 100% / 125% / 150% DPI.
!macro RAILSTEP idx y num txt
  ; rail steps are display-only (no page jump from the rail)
  StrCpy $RailBase ${y}
  IntOp $RailBase $RailBase + 22
  ${If} $RailActive == ${idx}
    !insertmacro DipCreate ${STY_L} ${EX_NONE} 1 ${y} 179 35 "" $0
    SetCtlColors $0 ${C_TEXT} ${C_ACTIVE}
    !insertmacro DipCreate ${STY_L} ${EX_NONE} 1 ${y} 2 35 "" $0
    SetCtlColors $0 ${C_ACCENT} ${C_ACCENT}
    !insertmacro MKTEXTB 19 $RailBase 16 ${STY_LM} "${num}" $0 $FntCns11 ${C_ACCENT} ${C_ACTIVE}
    !insertmacro MKTEXTB 41 $RailBase 130 ${STY_LM} "${txt}" $0 $FntSmall ${C_TEXT} ${C_ACTIVE}
  ${Else}
    !insertmacro DipCreate ${STY_L} ${EX_NONE} 1 ${y} 179 35 "" $0
    SetCtlColors $0 ${C_TEXT} ${C_RAIL}
    !insertmacro MKTEXTB 19 $RailBase 16 ${STY_LM} "${num}" $0 $FntCns11 ${C_DIM} ${C_RAIL}
    !insertmacro MKTEXTB 41 $RailBase 130 ${STY_LM} "${txt}" $0 $FntSmall ${C_SUB} ${C_RAIL}
  ${EndIf}
!macroend

!macro GEN_BUILDRAIL P
Function ${P}BuildRail
  ; rail x=1 y=39 w=179 h=405 (#121214) + 1px right divider at x=180
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 1 39 179 405 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_RAIL}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 180 39 1 405 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  ; vinyl 72x72 at (17,57) + caption
  ; The 16 frame bitmaps are created once in VinylInit and freed in VinylFree, so
  ; rebuilding the rail on every page creates no GDI bitmap at all (the previous
  ; NSD_SetStretchedBitmap call leaked one scaled HBITMAP per page switch): just
  ; show frame 0, which is rail-vinyl.bmp scaled to the control size for this DPI.
  !insertmacro DipCreate ${STY_BMP} ${EX_NONE} 17 57 72 72 "" $0
  StrCpy $VinCtl $0
  ${If} $VinBuf != 0
  ${AndIf} $VinFrames > 0
    System::Call '*$VinBuf(p .R1)'
    ${If} $R1 != 0
      SendMessage $VinCtl ${STM_SETIMAGE} 0 $R1
    ${EndIf}
  ${EndIf}
  !insertmacro MKTEXT 17 137 147 16 ${STY_LM} "NETMUSIC.VST3" $0 $FntCns11 ${C_SUB} ${C_RAIL}
  ; rail foot: top divider y=362, three lines y=377/396/416
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 1 362 179 1 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro MKTEXT 17 377 147 16 ${STY_LM} "FLAC / MP3 ORIGINAL" $0 $FntCns11 ${C_DIM} ${C_RAIL}
  !insertmacro MKTEXT 17 396 147 16 ${STY_LM} "BUNDLE INCLUDED" $0 $FntCns11 ${C_DIM} ${C_RAIL}
  !insertmacro MKTEXT 17 416 147 16 ${STY_LM} "MODELS LOCAL" $0 $FntCns11 ${C_DIM} ${C_RAIL}
  ${If} $RailUninst == 1
    !insertmacro RAILSTEP 1 170 "01" "确认卸载"
    !insertmacro RAILSTEP 2 205 "02" "正在移除"
    !insertmacro RAILSTEP 3 240 "03" "卸载完成"
  ${Else}
    !insertmacro RAILSTEP 1 170 "01" "安装方式"
    !insertmacro RAILSTEP 2 205 "02" "目录与扫描"
    !insertmacro RAILSTEP 3 240 "03" "正在写入"
    !insertmacro RAILSTEP 4 275 "04" "安装完成"
  ${EndIf}
FunctionEnd
!macroend

; ---------------------------------------------------------------------------
; Motion: vinyl rotation frames + short page-entry slide.
; The 16 vinyl frames are pre-rendered at build time (assets/rail-vinyl-f0..15.bmp,
; 22.5 degree steps, f0 === rail-vinyl.bmp), unpacked next to rail-vinyl.bmp in
; $PLUGINSDIR and loaded once at the exact control size for the current DPI, so a
; step is a plain STM_SETIMAGE swap: no runtime GDI drawing, nothing written to
; disk, nothing added to the install tree. Every bitmap created here is released
; in VinylFree (called from .onGUIEnd / un.onGUIEnd); the slide timer is page
; local and is killed when it finishes or when the page is left.
; ---------------------------------------------------------------------------
!macro GEN_ANIM P
Function ${P}VinylInit
  StrCpy $VinFrames 0
  StrCpy $VinIdx 0
  StrCpy $VinCtl ""
  StrCpy $VinBuf 0
  ${IfNot} ${FileExists} "$PLUGINSDIR\rail-vinyl.bmp"
    Return
  ${EndIf}
  IntOp $VinW 72 * $Dpi
  IntOp $VinW $VinW / 96
  ${If} $VinW < 16
    StrCpy $VinW 72
  ${EndIf}
  System::Alloc 64
  Pop $VinBuf
  StrCpy $R0 0
  ${Do}
    StrCpy $R1 "$PLUGINSDIR\rail-vinyl-f$R0.bmp"
    ${IfNot} ${FileExists} "$R1"
      ${ExitDo}
    ${EndIf}
    System::Call 'user32::LoadImageW(p 0, w "$R1", i 0, i $VinW, i $VinW, i 0x10) p .R2'
    ${If} $R2 == 0
      ${ExitDo}
    ${EndIf}
    IntOp $R3 $R0 * 4
    IntOp $R3 $R3 + $VinBuf
    System::Call '*$R3(p $R2)'
    IntOp $VinFrames $VinFrames + 1
    IntOp $R0 $R0 + 1
    ${If} $R0 >= 16
      ${ExitDo}
    ${EndIf}
  ${Loop}
  ; LogLine takes its text in $0 and uses $2..$5, so keep the caller's registers
  ; (UiSetProgress holds the target percentage in $0) intact across the log call
  Push $0
  Push $2
  Push $3
  Push $4
  Push $5
  StrCpy $0 "event=vinyl-init frames=$VinFrames size=$VinW"
  Call ${P}LogLine
  Pop $5
  Pop $4
  Pop $3
  Pop $2
  Pop $0
FunctionEnd

Function ${P}VinylStep
  ; The frame is derived from the percentage currently on screen (one full turn over
  ; 0..100%), never from a call counter, so the angle is deterministic and monotonic
  ; and can never drift back to the start just because a stage took more substeps.
  ${If} $VinCtl == ""
    Return
  ${EndIf}
  ; the page that owned the vinyl may already be gone (its handle could be recycled)
  System::Call 'user32::IsWindow(p $VinCtl) i .R0'
  ${If} $R0 == 0
    StrCpy $VinCtl ""
    Return
  ${EndIf}
  ${If} $VinFrames < 2
    Return
  ${EndIf}
  IntOp $R0 $DispPct * $VinFrames
  IntOp $R0 $R0 / 100
  IntOp $R0 $R0 % $VinFrames
  ${If} $R0 == $VinIdx
    Return
  ${EndIf}
  StrCpy $VinIdx $R0
  IntOp $R1 $VinIdx * 4
  IntOp $R1 $R1 + $VinBuf
  System::Call '*$R1(p .R2)'
  SendMessage $VinCtl ${STM_SETIMAGE} 0 $R2
  System::Call 'user32::UpdateWindow(p $VinCtl) i .R0'
  Push $0
  Push $2
  Push $3
  Push $4
  Push $5
  StrCpy $0 "event=vinyl-frame pct=$DispPct frame=$VinIdx"
  Call ${P}LogLine
  Pop $5
  Pop $4
  Pop $3
  Pop $2
  Pop $0
FunctionEnd

Function ${P}VinylFree
  ${If} $VinCtl != ""
    System::Call 'user32::IsWindow(p $VinCtl) i .R0'
    ${If} $R0 != 0
      SendMessage $VinCtl ${STM_SETIMAGE} 0 0
    ${EndIf}
    StrCpy $VinCtl ""
  ${EndIf}
  ${If} $VinBuf != 0
    StrCpy $R0 0
    ${Do}
      IntOp $R1 $R0 * 4
      IntOp $R1 $R1 + $VinBuf
      System::Call '*$R1(p .R2)'
      ${If} $R2 != 0
        System::Call 'gdi32::DeleteObject(p $R2)'
      ${EndIf}
      IntOp $R0 $R0 + 1
      ${If} $R0 >= 16
        ${ExitDo}
      ${EndIf}
    ${Loop}
    System::Free $VinBuf
    StrCpy $VinBuf 0
  ${EndIf}
  StrCpy $VinFrames 0
  StrCpy $VinFrames 0
FunctionEnd

; --- page entry slide: shift main content children (60 <= y < 440 DIP, x >= 200 DIP) by $R0 px ---
; The top bar, the rail and the footer (buttons + note) stay put.
Function ${P}TransShift
  ${If} $HPage == ""
    Return
  ${EndIf}
  IntOp $R7 200 * $Dpi
  IntOp $R7 $R7 / 96
  IntOp $R8 60 * $Dpi
  IntOp $R8 $R8 / 96
  IntOp $R6 440 * $Dpi
  IntOp $R6 $R6 / 96
  System::Call 'user32::GetWindow(p $HPage, i 5) p .R1'
  ${Do}
    ${If} $R1 == 0
      ${ExitDo}
    ${EndIf}
    System::Call '*(i 0, i 0) p .R2'
    System::Call 'user32::MapWindowPoints(p $R1, p $HPage, p $R2, i 1) i .R3'
    System::Call '*$R2(i .R4, i .R5)'
    System::Free $R2
    ${If} $R4 >= $R7
    ${AndIf} $R5 >= $R8
    ${AndIf} $R5 < $R6
      IntOp $R9 $R4 + $R0
      System::Call 'user32::SetWindowPos(p $R1, p 0, i $R9, i $R5, i 0, i 0, i 0x0015) i .R3'
    ${EndIf}
    System::Call 'user32::GetWindow(p $R1, i 2) p .R1'
  ${Loop}
FunctionEnd

Function ${P}TransStart
  StrCpy $TransLock 0
  StrCpy $TransStep 0
  StrCpy $TransOff 0
  ${If} $HPage == ""
    Return
  ${EndIf}
  IntOp $TransOff 14 * $Dpi
  IntOp $TransOff $TransOff / 96
  StrCpy $R0 $TransOff
  Call ${P}TransShift
  StrCpy $TransLock 1
  ${NSD_CreateTimer} ${P}TransTick 38
FunctionEnd

Function ${P}TransTick
  ; absolute slide offsets in DIP: 14 -> 9 -> 5 -> 2 -> 0; each step is scaled once and
  ; applied as (next - current) so the sum telescopes back to exactly 0 at any DPI
  StrCpy $R1 14
  StrCpy $R2 9
  ${If} $TransStep == 1
    StrCpy $R1 9
    StrCpy $R2 5
  ${ElseIf} $TransStep == 2
    StrCpy $R1 5
    StrCpy $R2 2
  ${ElseIf} $TransStep >= 3
    StrCpy $R1 2
    StrCpy $R2 0
  ${EndIf}
  IntOp $R1 $R1 * $Dpi
  IntOp $R1 $R1 / 96
  IntOp $R2 $R2 * $Dpi
  IntOp $R2 $R2 / 96
  IntOp $R0 $R2 - $TransOff
  StrCpy $TransOff $R2
  Call ${P}TransShift
  IntOp $TransStep $TransStep + 1
  ${If} $TransStep >= 4
    ${NSD_KillTimer} ${P}TransTick
    StrCpy $TransLock 0
  ${EndIf}
FunctionEnd

Function ${P}TransStop
  ${NSD_KillTimer} ${P}TransTick
  ; restore any remaining offset so a page left mid-slide never keeps a shifted layout
  ${If} $TransOff != 0
    IntOp $R0 $TransOff * -1
    Call ${P}TransShift
    StrCpy $TransOff 0
  ${EndIf}
  StrCpy $TransLock 0
  StrCpy $TransStep 0
FunctionEnd
!macroend

!macro GEN_FIXOUTER P
Function ${P}FixOuterWindow
  ; frameless window: strip WS_CAPTION(0xC00000) WS_THICKFRAME(0x40000) WS_MAXIMIZEBOX(0x10000)
  ; WS_MINIMIZEBOX(0x20000) WS_BORDER(0x800000) and keep WS_SYSMENU; client area is 820x499 DIP
  IntOp $1 820 * $Dpi
  IntOp $1 $1 / 96
  IntOp $2 499 * $Dpi
  IntOp $2 $2 / 96
  System::Call 'user32::GetWindowLongW(p $HWNDPARENT, i -16) i .r0'
  IntOp $3 $0 & 0x00C70000
  IntOp $4 $0 - $3
  System::Call 'user32::SetWindowLongW(p $HWNDPARENT, i -16, i $4) i .r0'
  System::Call 'user32::GetWindowLongW(p $HWNDPARENT, i -20) i .r0'
  System::Call '*(i 0, i 0, i $1, i $2) p .r5'
  System::Call 'user32::AdjustWindowRectEx(p $5, i $4, i 0, i $0) i .r6'
  System::Call '*$5(i .r6, i .r7, i .r8, i .r9)'
  System::Free $5
  IntOp $6 $8 - $6
  IntOp $7 $9 - $7
  System::Call 'user32::GetSystemMetrics(i 0) i .r8'
  System::Call 'user32::GetSystemMetrics(i 1) i .r9'
  IntOp $8 $8 - $6
  IntOp $8 $8 / 2
  IntOp $9 $9 - $7
  IntOp $9 $9 / 2
  System::Call 'user32::SetWindowPos(p $HWNDPARENT, p 0, i $8, i $9, i $6, i $7, i 0x0024)'
FunctionEnd
!macroend

!macro GEN_DRAG P
; Primary-button hover, driven by the existing 30 ms top-bar poll: no extra timer
; and no repaint at all while the hovered button does not change. Only HWNDs that
; the current page registered through MKPRIBTN are ever recoloured, so a recycled
; handle can never turn an unrelated label vermilion.
Function ${P}HoverTick
  ${If} $PriBtns == ""
    StrCpy $HoverBtn ""
    Return
  ${EndIf}
  StrCpy $R4 ""
  System::Call 'user32::GetForegroundWindow() p .R0'
  ${If} $R0 == $HWNDPARENT
    System::Call '*(i 0, i 0) p .R1'
    System::Call 'user32::GetCursorPos(p $R1) i .R2'
    System::Call '*$R1(i .R2, i .R3)'
    System::Free $R1
    StrCpy $R5 $PriBtns
    ${Do}
      ${If} $R5 == ""
        ${ExitDo}
      ${EndIf}
      StrCpy $R6 ""
      ${Do}
        StrCpy $R7 $R5 1
        ${If} $R7 == ""
        ${OrIf} $R7 == " "
          ${ExitDo}
        ${EndIf}
        StrCpy $R6 $R6$R7
        StrCpy $R5 $R5 "" 1
      ${Loop}
      ${If} $R6 != ""
        System::Call 'user32::IsWindow(p $R6) i .R0'
        ${If} $R0 != 0
          System::Call '*(i 0, i 0, i 0, i 0) p .R1'
          System::Call 'user32::GetWindowRect(p $R6, p $R1) i .R0'
          System::Call '*$R1(i .R8, i .R9, i .R0, i .R7)'
          System::Free $R1
          ${If} $R2 >= $R8
          ${AndIf} $R2 < $R0
          ${AndIf} $R3 >= $R9
          ${AndIf} $R3 < $R7
            StrCpy $R4 $R6
            ${ExitDo}
          ${EndIf}
        ${EndIf}
      ${EndIf}
      StrCpy $R7 $R5 1
      ${If} $R7 == " "
        StrCpy $R5 $R5 "" 1
      ${EndIf}
    ${Loop}
  ${EndIf}
  ${If} $R4 == $HoverBtn
    Return
  ${EndIf}
  ${If} $HoverBtn != ""
    System::Call 'user32::IsWindow(p $HoverBtn) i .R0'
    ${If} $R0 != 0
      SetCtlColors $HoverBtn ${C_WHITE} ${C_ACCENT}
      System::Call 'user32::InvalidateRect(p $HoverBtn, p 0, i 1) i .R0'
      System::Call 'user32::UpdateWindow(p $HoverBtn) i .R0'
    ${EndIf}
  ${EndIf}
  ${If} $R4 != ""
    SetCtlColors $R4 ${C_WHITE} ${C_ACCENT2}
    System::Call 'user32::InvalidateRect(p $R4, p 0, i 1) i .R0'
    System::Call 'user32::UpdateWindow(p $R4) i .R0'
  ${EndIf}
  StrCpy $HoverBtn $R4
FunctionEnd

Function ${P}TopDragTick
  ; hover first: the drag branch below returns early for every idle tick
  Call ${P}HoverTick
  ; frameless window drag without WndProc subclassing: poll VK_LBUTTON + cursor + window rect
  System::Call 'user32::GetAsyncKeyState(i 1) i .r0'
  IntOp $0 $0 & 0x8000
  ${If} $0 == 0
    StrCpy $DragActive 0
    Return
  ${EndIf}
  System::Call 'user32::GetForegroundWindow() p .r0'
  ${If} $0 != $HWNDPARENT
    StrCpy $DragActive 0
    Return
  ${EndIf}
  System::Call '*(i 0, i 0) p .r1'
  System::Call 'user32::GetCursorPos(p $1) i .r2'
  System::Call '*$1(i .r2, i .r3)'
  System::Free $1
  System::Call '*(i 0, i 0, i 0, i 0) p .r1'
  System::Call 'user32::GetWindowRect(p $HWNDPARENT, p $1) i .r4'
  System::Call '*$1(i .r4, i .r5, i .r6, i .r7)'
  System::Free $1
  ${If} $DragActive == 1
    IntOp $R0 $2 - $DragOffX
    IntOp $R1 $3 - $DragOffY
    System::Call 'user32::SetWindowPos(p $HWNDPARENT, p 0, i $R0, i $R1, i 0, i 0, i 0x0015)'
    Return
  ${EndIf}
  ; start dragging only when the press lands on the top bar outside the close hit area
  IntOp $R0 $2 - $4
  IntOp $R1 $3 - $5
  IntOp $R2 820 * $Dpi
  IntOp $R2 $R2 / 96
  IntOp $R3 39 * $Dpi
  IntOp $R3 $R3 / 96
  ${If} $R0 < 0
  ${OrIf} $R0 >= $R2
  ${OrIf} $R1 < 0
  ${OrIf} $R1 >= $R3
    Return
  ${EndIf}
  IntOp $R3 776 * $Dpi
  IntOp $R3 $R3 / 96
  ${If} $R0 >= $R3
    Return
  ${EndIf}
  StrCpy $DragActive 1
  StrCpy $DragOffX $R0
  StrCpy $DragOffY $R1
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

!macro MKFONT px weight face out
  IntOp $R0 ${px} * $Dpi
  IntOp $R0 $R0 / 96
  IntOp $R0 $R0 * -1
  System::Call 'gdi32::CreateFontW(i $R0, i 0, i 0, i 0, i ${weight}, i 0, i 0, i 0, i 1, i 0, i 0, i 5, i 0, w "${face}") p .r0'
  StrCpy ${out} $0
!macroend

!macro GEN_MKFONTS P
Function ${P}MakeFonts
  ; GDI CreateFontW takes exact negative pixel em-height (no point-size *4/3 rescale)
  ; and CLEARTYPE_QUALITY (5). Chinese text always uses the UI face (never SimSun bitmap
  ; fallback); pure ASCII technical labels use Consolas.
  !insertmacro MKFONT 22 700 "Microsoft YaHei UI" $FntTitle
  !insertmacro MKFONT 18 700 "Microsoft YaHei UI" $FntH18
  !insertmacro MKFONT 15 700 "Microsoft YaHei UI" $FntCard
  !insertmacro MKFONT 13 400 "Microsoft YaHei UI" $FntBody
  !insertmacro MKFONT 13 700 "Microsoft YaHei UI" $FntBtn
  !insertmacro MKFONT 13 700 "Microsoft YaHei UI" $FntBold13
  !insertmacro MKFONT 12 400 "Microsoft YaHei UI" $FntSmall
  !insertmacro MKFONT 12 700 "Microsoft YaHei UI" $FntBold12
  !insertmacro MKFONT 12 700 "Microsoft YaHei UI" $FntBtn12B
  !insertmacro MKFONT 12 600 "Microsoft YaHei UI" $FntBtn12S
  !insertmacro MKFONT 11 400 "Microsoft YaHei UI" $FntSmall11
  !insertmacro MKFONT 11 700 "Microsoft YaHei UI" $FntCk
  !insertmacro MKFONT 40 700 "Microsoft YaHei UI" $FntPct
  !insertmacro MKFONT 14 700 "Microsoft YaHei UI" $FntTick
  !insertmacro MKFONT 11 400 "Consolas" $FntCns11
  !insertmacro MKFONT 12 400 "Consolas" $FntCns12
  !insertmacro MKFONT 11 700 "Consolas" $FntCns11B
  !insertmacro MKFONT 14 400 "Consolas" $FntCns14
!insertmacro MKFONT 36 700 "Consolas" $FntPct36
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
  Call ${P}VinylInit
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
  StrCpy $SmDirArg ""
  StrCpy $DataDirArg ""
  StrCpy $NoShortcutsArg 0
  StrCpy $CleanUserData 0
  StrCpy $DryRunFile ""
  StrCpy $SimFlags ""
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
      ${ElseIf} $R1 == "/NOSHORTCUTS"
        StrCpy $NoShortcutsArg 1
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
      ${ElseIf} $R2 == "/STARTMENUDIR"
        StrCpy $SmDirArg $R3
      ${ElseIf} $R2 == "/DATADIR"
        StrCpy $DataDirArg $R3
      ${ElseIf} $R2 == "/CLEANUSERDATA"
        ${If} $R3 == "1"
          StrCpy $CleanUserData 1
        ${Else}
          StrCpy $CleanUserData 0
        ${EndIf}
      ${ElseIf} $R2 == "/NOSHORTCUTS"
        ${If} $R3 == "1"
          StrCpy $NoShortcutsArg 1
        ${Else}
          StrCpy $NoShortcutsArg 0
        ${EndIf}
      ${ElseIf} $R2 == "/UELEVDRY"
        StrCpy $DryRunFile $R3
      ${ElseIf} $R2 == "/UESIM"
        StrCpy $SimFlags $R3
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
      Call ${P}FailParam87
    ${EndIf}
    StrCpy $CurrentName $SubKeyArg
  ${EndIf}
  StrCpy $PrevName $CurrentName
  ${If} $PrevSubKeyArg != ""
    StrCpy $R0 $PrevSubKeyArg
    Call ${P}ValidateSubKey
    ${If} $R2 != 1
      Call ${P}FailParam87
    ${EndIf}
    StrCpy $PrevName $PrevSubKeyArg
  ${EndIf}
  ; FL registry root override
  StrCpy $FlBaseKey "${FL_DEFAULT_KEY}"
  ${If} $FlRegKeyArg != ""
    StrCpy $R0 $FlRegKeyArg
    Call ${P}ValidateFlRegKey
    ${If} $R2 != 1
      Call ${P}FailParam87
    ${EndIf}
    StrCpy $FlBaseKey $FlRegKeyArg
  ${EndIf}
  ; Issue #28: sandbox-only parameters are refused outside sandbox mode (exit 87)
  ${If} $Sandbox == 0
    ${If} $SmDirArg != ""
    ${OrIf} $DataDirArg != ""
    ${OrIf} $CleanUserData != 0
    ${OrIf} $DryRunFile != ""
    ${OrIf} $SimFlags != ""
      Call ${P}FailParam87
    ${EndIf}
  ${EndIf}
  ${If} $Sandbox == 1
    ${If} $SmDirArg != ""
      StrCpy $R0 $SmDirArg
      Call ${P}ValidateSandboxPath
      ${If} $R2 != 1
        Call ${P}FailParam87
      ${EndIf}
      ; never allow a sandbox shortcut root inside the real Start Menu
      StrCpy $R0 $SmDirArg
      StrCpy $R1 "$APPDATA\Microsoft\Windows\Start Menu"
      Call ${P}PathIsUnder
      ${If} $R2 == 1
        Call ${P}FailParam87
      ${EndIf}
      ReadEnvStr $R1 "PROGRAMDATA"
      ${If} $R1 != ""
        StrCpy $R1 "$R1\Microsoft\Windows\Start Menu"
        StrCpy $R0 $SmDirArg
        Call ${P}PathIsUnder
        ${If} $R2 == 1
          Call ${P}FailParam87
        ${EndIf}
      ${EndIf}
    ${EndIf}
    ${If} $DataDirArg != ""
      StrCpy $R0 $DataDirArg
      Call ${P}ValidateSandboxPath
      ${If} $R2 != 1
        Call ${P}FailParam87
      ${EndIf}
      ; never allow a sandbox data dir inside (or equal to a parent of) the real one
      StrCpy $R0 $DataDirArg
      StrCpy $R1 "$LOCALAPPDATA\NetmusicVST"
      Call ${P}PathIsUnder
      ${If} $R2 == 1
        Call ${P}FailParam87
      ${EndIf}
      StrCpy $R0 "$LOCALAPPDATA\NetmusicVST"
      StrCpy $R1 $DataDirArg
      Call ${P}PathIsUnder
      ${If} $R2 == 1
        Call ${P}FailParam87
      ${EndIf}
      StrCpy $R0 $DataDirArg
      Call ${P}NormalizeDir
      StrCpy $R8 $R2
      StrCpy $R0 "$LOCALAPPDATA"
      Call ${P}NormalizeDir
      ${If} $R8 == $R2
        Call ${P}FailParam87
      ${EndIf}
      StrCpy $R0 "$TEMP"
      Call ${P}NormalizeDir
      ${If} $R8 == $R2
        Call ${P}FailParam87
      ${EndIf}
      ReadEnvStr $R1 "USERPROFILE"
      ${If} $R1 != ""
        StrCpy $R0 $R1
        Call ${P}NormalizeDir
        ${If} $R8 == $R2
          Call ${P}FailParam87
        ${EndIf}
      ${EndIf}
    ${EndIf}
    ${If} $DryRunFile != ""
      StrCpy $R0 $DryRunFile
      Call ${P}ValidateSandboxPath
      ${If} $R2 != 1
        Call ${P}FailParam87
      ${EndIf}
      StrCpy $R0 $DryRunFile
      StrCpy $R1 "$LOCALAPPDATA\NetmusicVST"
      Call ${P}PathIsUnder
      ${If} $R2 == 1
        Call ${P}FailParam87
      ${EndIf}
    ${EndIf}
    ${If} $SimFlags != ""
      StrCpy $R0 $SimFlags
      StrCpy $R1 "abcdefghijklmnopqrstuvwxyz0123456789,"
      Call ${P}ValidateChars
      ${If} $R2 != 1
        Call ${P}FailParam87
      ${EndIf}
    ${EndIf}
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

Function ${P}IsDriveRoot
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

Function ${P}StrStartsWith
  ; $R0 haystack, $R1 prefix -> $R2 = 1/0 (case-insensitive)
  StrCpy $R2 0
  StrLen $R3 $R1
  ${If} $R3 == 0
    StrCpy $R2 1
    Return
  ${EndIf}
  StrLen $R4 $R0
  ${If} $R4 < $R3
    Return
  ${EndIf}
  StrCpy $R5 $R0 $R3
  ${If} $R5 == $R1
    StrCpy $R2 1
  ${EndIf}
FunctionEnd

Function ${P}PathIsUnder
  ; $R0 path, $R1 root -> $R2 = 1 if path equals root or lies inside it (case-insensitive)
  StrCpy $R8 $R1
  Call ${P}NormalizeDir
  StrCpy $R9 $R2
  StrCpy $R0 $R8
  Call ${P}NormalizeDir
  StrCpy $R8 $R2
  ${If} $R9 == $R8
    StrCpy $R2 1
    Return
  ${EndIf}
  StrCpy $R0 "$R8\"
  StrCpy $R1 $R0
  StrCpy $R0 $R9
  Call ${P}StrStartsWith
FunctionEnd

Function ${P}ValidateSandboxPath
  ; $R0 path -> $R2 = 1 valid sandbox absolute path / 0 invalid
  ; rules: non-empty, length <= 240, "X:\..." drive path, not a drive root, no "..",
  ; no CR/LF or wildcard/quote/pipe characters, ':' only as the drive separator
  StrCpy $R2 0
  StrCpy $R9 $R0
  StrLen $R3 $R9
  ${If} $R3 < 4
    Return
  ${EndIf}
  ${If} $R3 > 240
    Return
  ${EndIf}
  StrCpy $R4 $R9 1 1
  ${If} $R4 != ":"
    Return
  ${EndIf}
  StrCpy $R4 $R9 1 2
  ${If} $R4 != "\"
    Return
  ${EndIf}
  StrCpy $R4 $R9 1 0
  StrCpy $R5 "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
  StrCpy $R6 0
  StrCpy $R7 0
  ${Do}
    StrCpy $R8 $R5 1 $R6
    ${If} $R8 == ""
      ${ExitDo}
    ${EndIf}
    ${If} $R8 == $R4
      StrCpy $R7 1
      ${ExitDo}
    ${EndIf}
    IntOp $R6 $R6 + 1
  ${Loop}
  ${If} $R7 != 1
    Return
  ${EndIf}
  StrCpy $R6 0
  ${Do}
    StrCpy $R4 $R9 1 $R6
    ${If} $R4 == ""
      ${ExitDo}
    ${EndIf}
    ${If} $R4 == "$\r"
    ${OrIf} $R4 == "$\n"
    ${OrIf} $R4 == '"'
    ${OrIf} $R4 == "*"
    ${OrIf} $R4 == "?"
    ${OrIf} $R4 == "<"
    ${OrIf} $R4 == ">"
    ${OrIf} $R4 == "|"
      Return
    ${EndIf}
    ${If} $R4 == ":"
    ${AndIf} $R6 != 1
      Return
    ${EndIf}
    IntOp $R6 $R6 + 1
  ${Loop}
  StrCpy $R0 $R9
  StrCpy $R1 ".."
  Call ${P}StrContains
  ${If} $R2 == 1
    StrCpy $R2 0
    Return
  ${EndIf}
  StrCpy $R0 $R9
  Call ${P}IsDriveRoot
  ${If} $R2 == 1
    StrCpy $R2 0
    Return
  ${EndIf}
  StrCpy $R2 1
FunctionEnd

Function ${P}WriteExitCodeIfChild
  ; write $FinalExitCode for an elevated silent child so its parent can mirror it
  ${If} $ElevatedChild == 1
  ${AndIf} $ExitCodeFile != ""
    FileOpen $9 "$ExitCodeFile" w
    ${If} $9 != ""
      FileWrite $9 "$FinalExitCode"
      FileClose $9
    ${EndIf}
  ${EndIf}
FunctionEnd

Function ${P}FailParam87
  ; invalid / forbidden command line parameter: mirror exit code 87 to an elevated
  ; silent parent (if any) and quit before any file or registry side effect
  StrCpy $FinalExitCode 87
  Call ${P}WriteExitCodeIfChild
  SetErrorLevel 87
  Quit
FunctionEnd

Function ${P}ValidateChars
  ; $R0 string, $R1 allowed characters -> $R2 = 1 valid / 0 invalid
  StrCpy $R2 0
  StrCpy $R8 0
  ${Do}
    StrCpy $R3 $R0 1 $R8
    ${If} $R3 == ""
      ${ExitDo}
    ${EndIf}
    StrCpy $R4 0
    StrCpy $R5 0
    ${Do}
      StrCpy $R6 $R1 1 $R4
      ${If} $R6 == ""
        ${ExitDo}
      ${EndIf}
      ${If} $R6 == $R3
        StrCpy $R5 1
        ${ExitDo}
      ${EndIf}
      IntOp $R4 $R4 + 1
    ${Loop}
    ${If} $R5 == 0
      Return
    ${EndIf}
    IntOp $R8 $R8 + 1
  ${Loop}
  StrCpy $R2 1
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
!insertmacro GEN_DRAG ""
!insertmacro GEN_ANIM ""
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
  File "${T_ASSETS_DIR}\rail-vinyl-f0.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f1.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f2.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f3.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f4.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f5.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f6.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f7.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f8.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f9.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f10.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f11.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f12.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f13.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f14.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f15.bmp"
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

Function .onGUIEnd
  ; release the pre-rendered vinyl frames and the source bitmap
  Call VinylFree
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
  ; remove any Start Menu shortcut the previous installation recorded (covers old
  ; uninstallers that predate NetmusicSmPath; the new uninstaller removes its own)
  Call DeleteOldShortcut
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

; ---------------------------------------------------------------------------
; Issue #28: Start Menu uninstall shortcut (create / clean)
; ---------------------------------------------------------------------------
Function BuildSmPath
  ; -> $SmDir (dedicated Netmusic sub folder) and $SmPath (<dir>\卸载 Netmusic VST3.lnk)
  StrCpy $SmDir ""
  StrCpy $SmPath ""
  ${If} $Sandbox == 1
  ${AndIf} $SmDirArg != ""
    StrCpy $R0 $SmDirArg
    Call NormalizeDir
    StrCpy $SmDir "$R2\Netmusic"
    StrCpy $SmPath "$SmDir\卸载 Netmusic VST3.lnk"
    Return
  ${EndIf}
  ; production: CurrentUser -> user Programs, AllUsers -> common Programs
  ${If} $InstallMode == 1
    SetShellVarContext all
  ${Else}
    SetShellVarContext current
  ${EndIf}
  StrCpy $SmDir "$SMPROGRAMS\Netmusic"
  StrCpy $SmPath "$SmDir\卸载 Netmusic VST3.lnk"
  SetShellVarContext current
FunctionEnd

Function CreateUninstallShortcut
  StrCpy $SmDir ""
  StrCpy $SmPath ""
  ${If} $NoShortcutsArg == 1
    StrCpy $0 "event=shortcut skipped reason=noshortcuts"
    Call LogLine
    Return
  ${EndIf}
  ${IfNot} ${FileExists} "$INSTDIR\Uninstall.exe"
    StrCpy $0 "event=shortcut skipped reason=no-uninstaller"
    Call LogLine
    Return
  ${EndIf}
  Call BuildSmPath
  ${If} $SmPath == ""
    Return
  ${EndIf}
  ClearErrors
  CreateDirectory "$SmDir"
  Delete "$SmPath"
  StrCpy $R0 "/CURRENTUSER"
  ${If} $InstallMode == 1
    StrCpy $R0 "/ALLUSERS"
  ${EndIf}
  CreateShortCut "$SmPath" "$INSTDIR\Uninstall.exe" "$R0" "$INSTDIR\Uninstall.exe" 0 SW_SHOWNORMAL "" "卸载 Netmusic VST3"
  ${IfNot} ${FileExists} "$SmPath"
    StrCpy $SmDir ""
    StrCpy $SmPath ""
    StrCpy $0 "event=shortcut failed"
    Call LogLine
    Return
  ${EndIf}
  StrCpy $0 "event=shortcut created path=$SmPath args=$R0"
  Call LogLine
FunctionEnd

Function DeleteOldShortcut
  ; remove the previous installation's Start Menu shortcut recorded in its uninstall key
  StrCpy $R0 ""
  ${If} $Sandbox == 1
    ReadRegStr $R0 HKCU "${UNINSTALL_KEY_BASE}\$PrevName" "NetmusicSmPath"
  ${ElseIf} $PrevKeyHive == 1
    ReadRegStr $R0 HKLM "${UNINSTALL_KEY_BASE}\$PrevName" "NetmusicSmPath"
  ${Else}
    ReadRegStr $R0 HKCU "${UNINSTALL_KEY_BASE}\$PrevName" "NetmusicSmPath"
  ${EndIf}
  ${If} $R0 == ""
    Return
  ${EndIf}
  StrCpy $R8 "\卸载 Netmusic VST3.lnk"
  StrLen $R9 $R8
  StrLen $R1 $R0
  ${If} $R1 <= $R9
    Return
  ${EndIf}
  IntOp $R7 $R9 * -1
  StrCpy $R2 $R0 "" $R7
  ${If} $R2 != $R8
    Return
  ${EndIf}
  Delete "$R0"
  IntOp $R5 $R1 - $R9
  StrCpy $R6 $R0 $R5
  StrCpy $R8 "\Netmusic"
  StrLen $R9 $R8
  StrLen $R1 $R6
  ${If} $R1 > $R9
    IntOp $R7 $R9 * -1
    StrCpy $R2 $R6 "" $R7
    ${If} $R2 == $R8
      RMDir "$R6"
    ${EndIf}
  ${EndIf}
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
  ; sandbox data-dir override recorded only for sandbox installs (never production)
  StrCpy $DataDirMeta ""
  ${If} $Sandbox == 1
  ${AndIf} $DataDirArg != ""
    StrCpy $R0 $DataDirArg
    Call NormalizeDir
    StrCpy $DataDirMeta $R2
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
  ${If} $SmPath != ""
    !insertmacro WRITE_UNINSTALL_VAL "NetmusicSmPath" '"$SmPath"'
    !insertmacro WRITE_UNINSTALL_VAL "NetmusicSmDir" '"$SmDir"'
  ${EndIf}
  ${If} $DataDirMeta != ""
    !insertmacro WRITE_UNINSTALL_VAL "NetmusicDataDir" '"$DataDirMeta"'
  ${EndIf}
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
  ; --- animated sub-steps (GUI only): the displayed percentage walks from the
  ; last painted value up to $0 in three steps that never exceed $0 and never go
  ; backwards, repainting only the pct label, the 4px fill bar and the 72x72
  ; vinyl tile (no page-wide repaint, no WM_PRINT). ---
  ${IfNot} ${Silent}
  ${AndIf} $P3Pct != ""
    ${If} $DispPct > $0
      StrCpy $DispPct $0
    ${EndIf}
    ${If} $DispPct < $0
      StrCpy $R5 1
      ${Do}
        IntOp $R6 $0 - $DispPct
        IntOp $R6 $R6 * $R5
        IntOp $R6 $R6 / 3
        IntOp $R6 $R6 + $DispPct
        StrCpy $R0 $R6
        Call P3PaintPct
        Call VinylStep
        Sleep 10
        IntOp $R5 $R5 + 1
        ${If} $R5 > 3
          ${ExitDo}
        ${EndIf}
      ${Loop}
    ${Else}
      Call VinylStep
    ${EndIf}
  ${EndIf}
  StrCpy $DispPct $0
  ${If} $P3Stage != ""
    ${NSD_SetText} $P3Stage $1
  ${EndIf}
  ${If} $P3Pct != ""
    StrCpy $R1 "$0%"
    ${NSD_SetText} $P3Pct $R1
  ${EndIf}
  ${If} $P3Fill != ""
    IntOp $R2 594 * $Dpi
    IntOp $R2 $R2 / 96
    IntOp $R3 $R2 * $0
    IntOp $R3 $R3 / 100
    ${If} $R3 < 1
      StrCpy $R3 1
    ${EndIf}
    IntOp $R4 4 * $Dpi
    IntOp $R4 $R4 / 96
    System::Call 'user32::SetWindowPos(p $P3Fill, p 0, i 0, i 0, i $R3, i $R4, i 0x0016)'
  ${EndIf}
  ; only the three widgets that actually changed are repainted (no page-wide erase)
  ${If} $P3Stage != ""
    System::Call 'user32::InvalidateRect(p $P3Stage, p 0, i 1) i .r2'
    System::Call 'user32::UpdateWindow(p $P3Stage) i .r2'
  ${EndIf}
  ${If} $P3Pct != ""
    System::Call 'user32::InvalidateRect(p $P3Pct, p 0, i 1) i .r2'
    System::Call 'user32::UpdateWindow(p $P3Pct) i .r2'
  ${EndIf}
  ${If} $P3Fill != ""
    System::Call 'user32::InvalidateRect(p $P3Fill, p 0, i 1) i .r2'
    System::Call 'user32::UpdateWindow(p $P3Fill) i .r2'
  ${EndIf}
FunctionEnd

Function P3PaintPct
  ; $R0 = pct 0..100 -> repaint only the percentage label and the 4px fill bar
  StrCpy $DispPct $R0
  ${If} $P3Pct != ""
    StrCpy $R1 "$R0%"
    ${NSD_SetText} $P3Pct $R1
    System::Call 'user32::UpdateWindow(p $P3Pct) i .r2'
  ${EndIf}
  ${If} $P3Fill != ""
    IntOp $R2 594 * $Dpi
    IntOp $R2 $R2 / 96
    IntOp $R3 $R2 * $R0
    IntOp $R3 $R3 / 100
    ${If} $R3 < 1
      StrCpy $R3 1
    ${EndIf}
    IntOp $R4 4 * $Dpi
    IntOp $R4 $R4 / 96
    System::Call 'user32::SetWindowPos(p $P3Fill, p 0, i 0, i 0, i $R3, i $R4, i 0x0016)'
    System::Call 'user32::UpdateWindow(p $P3Fill) i .r2'
  ${EndIf}
FunctionEnd

Function UiSetTag
  ; $R0 = tag hwnd, $R1 = text hwnd, $R2 = 0 pending / 1 running / 2 ok / 3 err
  ${If} $R0 == ""
    Return
  ${EndIf}
  ${If} $R2 == 1
    SetCtlColors $R0 ${C_ACCENT} ${C_CARD}
    ${NSD_SetText} $R0 "[..]"
  ${ElseIf} $R2 == 2
    SetCtlColors $R0 ${C_OK} ${C_CARD}
    ${NSD_SetText} $R0 "[OK]"
  ${ElseIf} $R2 == 3
    SetCtlColors $R0 ${C_ERR} ${C_CARD}
    ${NSD_SetText} $R0 "[!!]"
  ${Else}
    SetCtlColors $R0 ${C_DIM} ${C_CARD}
    ${NSD_SetText} $R0 "[--]"
  ${EndIf}
  ${If} $R1 != ""
    ${If} $R2 == 3
      SetCtlColors $R1 ${C_ERR} ${C_CARD}
    ${ElseIf} $R2 == 0
      SetCtlColors $R1 ${C_SUB} ${C_CARD}
    ${Else}
      SetCtlColors $R1 ${C_TEXT} ${C_CARD}
    ${EndIf}
  ${EndIf}
  System::Call 'user32::InvalidateRect(p $R0, p 0, i 1)'
  System::Call 'user32::UpdateWindow(p $R0)'
  ${If} $R1 != ""
    System::Call 'user32::InvalidateRect(p $R1, p 0, i 1)'
    System::Call 'user32::UpdateWindow(p $R1)'
  ${EndIf}
  ; advance the vinyl one frame per tag change (GUI only; silent has no controls)
  Call VinylStep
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
  ; keep the top-right MODE tag in sync with the selected option
  ${If} $ModeTag != ""
    StrCpy $ModeTagText "MODE: CURRENT USER"
    ${If} $InstallModeSel == 1
      StrCpy $ModeTagText "MODE: ALL USERS"
    ${EndIf}
    ${NSD_SetText} $ModeTag $ModeTagText
  ${EndIf}
  ${If} $CAFrame == ""
    Return
  ${EndIf}
  ${If} $InstallModeSel == 1
    ; row B (All Users) selected
    SetCtlColors $CBFrame ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $CBIn ${C_TEXT} ${C_SELCARD}
    SetCtlColors $CBRadioOuter ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $CBRadioIn ${C_SELCARD} ${C_SELCARD}
    SetCtlColors $CBRadioDot ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $CBTitle ${C_TEXT} ${C_SELCARD}
    SetCtlColors $CBDesc ${C_SUB} ${C_SELCARD}
    SetCtlColors $CBTag ${C_ACCENT} ${C_SELCARD}
    ; row A (Current User) unselected
    SetCtlColors $CAFrame ${C_LINE} ${C_LINE}
    SetCtlColors $CAIn ${C_TEXT} ${C_CARD}
    SetCtlColors $CARadioOuter ${C_STRONG} ${C_STRONG}
    SetCtlColors $CARadioIn ${C_CARD} ${C_CARD}
    SetCtlColors $CARadioDot ${C_CARD} ${C_CARD}
    SetCtlColors $CATitle ${C_TEXT} ${C_CARD}
    SetCtlColors $CADesc ${C_SUB} ${C_CARD}
    SetCtlColors $CATag ${C_SUB} ${C_CARD}
  ${Else}
    ; row A (Current User) selected
    SetCtlColors $CAFrame ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $CAIn ${C_TEXT} ${C_SELCARD}
    SetCtlColors $CARadioOuter ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $CARadioIn ${C_SELCARD} ${C_SELCARD}
    SetCtlColors $CARadioDot ${C_ACCENT} ${C_ACCENT}
    SetCtlColors $CATitle ${C_TEXT} ${C_SELCARD}
    SetCtlColors $CADesc ${C_SUB} ${C_SELCARD}
    ; row B (All Users) unselected
    SetCtlColors $CBFrame ${C_LINE} ${C_LINE}
    SetCtlColors $CBIn ${C_TEXT} ${C_CARD}
    SetCtlColors $CBRadioOuter ${C_STRONG} ${C_STRONG}
    SetCtlColors $CBRadioIn ${C_CARD} ${C_CARD}
    SetCtlColors $CBRadioDot ${C_CARD} ${C_CARD}
    SetCtlColors $CBTitle ${C_TEXT} ${C_CARD}
    SetCtlColors $CBDesc ${C_SUB} ${C_CARD}
    SetCtlColors $CBTag ${C_SUB} ${C_CARD}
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
  ; NSIS truncates its own /LOG file when the install sections start, so report the
  ; loaded vinyl frame count here (once per install) instead of only at GUI init
  StrCpy $0 "event=vinyl-ready frames=$VinFrames size=$VinW ctl=$VinCtl"
  Call LogLine
  StrCpy $0 2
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
  Call CreateUninstallShortcut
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
  StrCpy $0 "event=vinyl-frames total=$VinFrames last=$VinIdx"
  Call LogLine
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
  !insertmacro CLRPRIBTN
  ${If} $AutoUpdateFlow != 1
    Abort
  ${EndIf}
  StrCpy $CurPage 0
  StrCpy $RailActive 0
  StrCpy $HPage ""
  StrCpy $WaitFill ""
  StrCpy $WaitTrack ""
  StrCpy $ModeTag ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  !insertmacro MKTOPBAR "" "安装程序"
  Call BuildRail
  Call SetModeTagText
  !insertmacro MKKICK "00 // WAITING FOR HOST"
  !insertmacro MKMODETAG
  !insertmacro MKTEXT 203 90 594 24 ${STY_L} "等待 FL Studio 退出" $0 $FntH18 ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 203 118 594 36 ${STY_L} "正在等待宿主进程（PID $WaitPid）退出后自动完成覆盖安装。请先保存工程并关闭 FL Studio；安装器不会强行结束该进程。" $0 $FntSmall ${C_SUB} ${C_BG}
  !insertmacro MKTEXT 203 166 430 22 ${STY_LM} "等待宿主进程退出…" $0 $FntSmall ${C_SUB} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 200 594 4 "" $WaitTrack
  SetCtlColors $WaitTrack ${C_ACTIVE} ${C_ACTIVE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 200 4 4 "" $WaitFill
  SetCtlColors $WaitFill ${C_ACCENT} ${C_ACCENT}
  !insertmacro MKTEXT 203 218 594 34 ${STY_L} "最长等待 30 分钟；超时会自动取消本次自动更新，稍后仍可手动运行安装程序。" $0 $FntSmall11 ${C_DIM} ${C_BG}
  !insertmacro MKFOOT "自动更新：插件已下载并校验新版本，安装器等待宿主退出后覆盖安装。" $FootNote
  !insertmacro MKSECBTN 693 455 104 33 "取消" $WaitCancelOut $WaitCancelIn $FntBtn12S
  ${NSD_OnClick} $WaitCancelOut OnWaitCancel
  ${NSD_OnClick} $WaitCancelIn OnWaitCancel
  System::Call 'kernel32::GetTickCount() i .r0'
  StrCpy $WaitStartTick $0
  StrCpy $WaitAnim 0
  !insertmacro MKDRAG ""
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
    IntOp $R1 $R1 % 594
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
  !insertmacro CLRPRIBTN
FunctionEnd

Function OnWaitCancel
  Pop $0
  SetErrorLevel 1223
  SendMessage $HWNDPARENT ${WM_CLOSE} 0 0
FunctionEnd

Function SetModeTagText
  StrCpy $ModeTagText "MODE: CURRENT USER"
  ${If} $InstallModeSel == 1
    StrCpy $ModeTagText "MODE: ALL USERS"
  ${EndIf}
FunctionEnd

; ---------------------------------------------------------------------------
; 01 安装方式
; ---------------------------------------------------------------------------
Function P1Create
  !insertmacro CLRPRIBTN
  ${If} $AutoUpdateFlow == 1
    Abort
  ${EndIf}
  StrCpy $CurPage 1
  StrCpy $RailActive 1
  StrCpy $HPage ""
  StrCpy $CAFrame ""
  StrCpy $CBFrame ""
  StrCpy $ModeTag ""
  StrCpy $InfoEdit ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  !insertmacro MKTOPBAR "" "安装程序"
  Call BuildRail
  Call SetModeTagText
  !insertmacro MKKICK "01 // INSTALL MODE"
  !insertmacro MKMODETAG
  !insertmacro MKTEXT 203 90 594 25 ${STY_L} "选择安装方式" $0 $FntH18 ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 203 118 594 18 ${STY_L} "两种模式装出的插件完全一致，只是写入位置与系统权限范围不同。" $0 $FntSmall ${C_SUB} ${C_BG}
  ; --- option row B (top): All Users ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 150 594 61 "" $CBFrame
  SetCtlColors $CBFrame ${C_LINE} ${C_LINE}
  ${NSD_OnClick} $CBFrame OnPickAU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 151 592 59 "" $CBIn
  SetCtlColors $CBIn ${C_TEXT} ${C_CARD}
  ${NSD_OnClick} $CBIn OnPickAU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 218 165 14 14 "" $CBRadioOuter
  SetCtlColors $CBRadioOuter ${C_STRONG} ${C_STRONG}
  ${NSD_OnClick} $CBRadioOuter OnPickAU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 219 166 12 12 "" $CBRadioIn
  SetCtlColors $CBRadioIn ${C_CARD} ${C_CARD}
  ${NSD_OnClick} $CBRadioIn OnPickAU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 221 168 6 6 "" $CBRadioDot
  SetCtlColors $CBRadioDot ${C_CARD} ${C_CARD}
  ${NSD_OnClick} $CBRadioDot OnPickAU
  !insertmacro MKTEXT 243 161 360 18 ${STY_LM} "为所有用户安装" $CBTitle $FntBold13 ${C_TEXT} ${C_CARD}
  ${NSD_OnClick} $CBTitle OnPickAU
  !insertmacro MKTEXT 243 182 500 16 ${STY_LM} "写入 C:\Program Files\Common Files\VST3\Netmusic，所有系统用户可用" $CBDesc $FntSmall11 ${C_SUB} ${C_CARD}
  ${NSD_OnClick} $CBDesc OnPickAU
  !insertmacro MKTEXT 640 164 143 16 ${STY_LCR} "需管理员授权" $CBTag $FntSmall11 ${C_SUB} ${C_CARD}
  ${NSD_OnClick} $CBTag OnPickAU
  ; --- option row A (bottom): Current User ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 221 594 61 "" $CAFrame
  SetCtlColors $CAFrame ${C_LINE} ${C_LINE}
  ${NSD_OnClick} $CAFrame OnPickCU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 222 592 59 "" $CAIn
  SetCtlColors $CAIn ${C_TEXT} ${C_CARD}
  ${NSD_OnClick} $CAIn OnPickCU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 218 236 14 14 "" $CARadioOuter
  SetCtlColors $CARadioOuter ${C_STRONG} ${C_STRONG}
  ${NSD_OnClick} $CARadioOuter OnPickCU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 219 237 12 12 "" $CARadioIn
  SetCtlColors $CARadioIn ${C_CARD} ${C_CARD}
  ${NSD_OnClick} $CARadioIn OnPickCU
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 221 239 6 6 "" $CARadioDot
  SetCtlColors $CARadioDot ${C_CARD} ${C_CARD}
  ${NSD_OnClick} $CARadioDot OnPickCU
  !insertmacro MKTEXT 243 232 360 18 ${STY_LM} "仅当前用户安装（推荐）" $CATitle $FntBold13 ${C_TEXT} ${C_CARD}
  ${NSD_OnClick} $CATitle OnPickCU
  !insertmacro MKTEXT 243 253 500 16 ${STY_LM} "写入 %LOCALAPPDATA%\Programs\Common\VST3\Netmusic，全程不弹 UAC" $CADesc $FntSmall11 ${C_SUB} ${C_CARD}
  ${NSD_OnClick} $CADesc OnPickCU
  !insertmacro MKTEXT 640 235 143 16 ${STY_LCR} "免管理员" $CATag $FntSmall11 ${C_SUB} ${C_CARD}
  ${NSD_OnClick} $CATag OnPickCU
  !insertmacro MKTEXT 203 292 594 18 ${STY_L} "下一步可查看自动检测到的 FL Studio 路径与搜索路径登记选项。" $0 $FntSmall ${C_SUB} ${C_BG}
  Call ShowInfoBeforeIfResearch
  Call UpdateModeCards
  ; --- footer ---
  !insertmacro MKFOOT "免管理员模式全程不弹 UAC；管理员模式仅提权一次" $FootNote
  !insertmacro MKPRIBTN 693 455 104 33 "下一步" $P1Next $FntBtn12B
  ${NSD_OnClick} $P1Next OnP1Next
  !insertmacro MKDRAG ""
  Call FixZOrder
  Call TransStart
  nsDialogs::Show
FunctionEnd

Function P1Leave
  StrCpy $VinCtl ""
  Call TransStop
  !insertmacro CLRPRIBTN
FunctionEnd

Function ShowInfoBeforeIfResearch
  ; Public builds hide the info box; only non-commercial-research builds show it.
  StrCpy $R0 $InfoBeforeText
  StrCpy $R1 "仅限非商业研究"
  Call StrContains
  ${If} $R2 != 1
    Return
  ${EndIf}
  !insertmacro MKTEXT 203 322 594 17 ${STY_LM} "安装前说明" $0 $FntBold12 ${C_TEXT} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 341 594 99 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreateClass EDIT ${STY_INFO} ${EX_NONE} 204 342 592 97 "" $InfoEdit
  SetCtlColors $InfoEdit ${C_SUB} ${C_GROOVE}
  SendMessage $InfoEdit ${WM_SETFONT} $FntSmall11 1
  SendMessage $InfoEdit 0x00D3 3 0x000A000A
  ${NSD_SetText} $InfoEdit "$InfoBeforeText"
  SendMessage $InfoEdit ${EM_SETREADONLY} 1 0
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
  ; ignore clicks while the page-entry slide is still running (prevents double-jump)
  ${If} $TransLock == 1
    Return
  ${EndIf}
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
  !insertmacro CLRPRIBTN
  ${If} $AutoUpdateFlow == 1
    Abort
  ${EndIf}
  StrCpy $CurPage 2
  StrCpy $RailActive 2
  StrCpy $HPage ""
  StrCpy $DirEdit ""
  StrCpy $P2Error ""
  StrCpy $ModeTag ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  !insertmacro MKTOPBAR "" "安装程序"
  Call BuildRail
  Call SetModeTagText
  !insertmacro MKKICK "02 // TARGET & SEARCH PATH"
  !insertmacro MKMODETAG
  !insertmacro MKTEXT 203 90 594 25 ${STY_L} "安装位置与宿主扫描" $0 $FntH18 ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 203 118 594 18 ${STY_L} "安装目录直接包含 Netmusic.vst3 文件夹，不会额外多套一层目录。" $0 $FntSmall ${C_SUB} ${C_BG}
  ; --- mode bar ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 150 594 40 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 151 592 38 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_CARD}
  StrCpy $ModeSummary "仅当前用户（免管理员）"
  ${If} $InstallModeSel == 1
    StrCpy $ModeSummary "为所有用户（需管理员）"
  ${EndIf}
  !insertmacro MKTEXT 216 161 60 18 ${STY_LM} "安装模式：" $0 $FntSmall ${C_SUB} ${C_CARD}
  !insertmacro MKTEXT 276 161 320 18 ${STY_LM} "$ModeSummary" $0 $FntBold12 ${C_TEXT} ${C_CARD}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 742 159 42 22 "" $P2ModeBtnOut
  SetCtlColors $P2ModeBtnOut ${C_STRONG} ${C_STRONG}
  ${NSD_OnClick} $P2ModeBtnOut OnP2ChangeMode
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 743 160 40 20 "更改" $P2ModeBtnIn
  SetCtlColors $P2ModeBtnIn ${C_TEXT} ${C_BG}
  SendMessage $P2ModeBtnIn ${WM_SETFONT} $FntSmall11 1
  ; text is supplied at creation time (single-line statics created empty and filled
  ; later sit 1px higher than labels created with their text)
  ${NSD_OnClick} $P2ModeBtnIn OnP2ChangeMode
  ; --- dir label row ---
  !insertmacro MKTEXT 203 202 120 18 ${STY_LM} "安装目录" $0 $FntBold12 ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 600 202 197 17 ${STY_LCR} "直接存放 Netmusic.vst3" $0 $FntSmall11 ${C_DIM} ${C_BG}
  ; --- dir input row ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 226 520 34 "" $0
  SetCtlColors $0 ${C_STRONG} ${C_STRONG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 227 518 32 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_GROOVE}
  !insertmacro DipCreateClass EDIT ${STY_EDITNB} ${EX_NONE} 213 231 502 24 "" $DirEdit
  SetCtlColors $DirEdit ${C_TEXT} ${C_GROOVE}
  SendMessage $DirEdit ${WM_SETFONT} $FntCns11 1
  SendMessage $DirEdit 0x00D3 3 0x00000000
  Call ComputeAutoDir
  ${If} $DirUserEdited != 1
    StrCpy $DirChosen $DirAutoValue
  ${EndIf}
  ${NSD_SetText} $DirEdit "$DirChosen"
  ${NSD_OnNotify} $DirEdit OnP2Change
  !insertmacro MKSECBTN 731 226 66 34 "浏览…" $P2BrowseOut $P2BrowseIn $FntBtn12S
  ${NSD_OnClick} $P2BrowseOut OnP2Browse
  ${NSD_OnClick} $P2BrowseIn OnP2Browse
  ; --- FL card ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 274 594 152 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 275 592 150 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_CARD}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 311 592 1 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 368 592 1 "" $0
  SetCtlColors $0 ${C_LINE2} ${C_LINE2}
  ${If} $FlDetected == 1
    !insertmacro DipCreate ${STY_L} ${EX_NONE} 216 290 6 6 "" $FlLed
    SetCtlColors $FlLed ${C_OK} ${C_OK}
    StrCpy $R0 "已检测到 FL Studio"
  ${Else}
    !insertmacro DipCreate ${STY_L} ${EX_NONE} 216 290 6 6 "" $FlLed
    SetCtlColors $FlLed ${C_DIM} ${C_DIM}
    StrCpy $R0 "未检测到 FL Studio（仍可安装，稍后可在 FL 中手动添加搜索路径）"
  ${EndIf}
  !insertmacro MKTEXT 230 283 200 18 ${STY_LM} "$R0" $FlLedText $FntBold12 ${C_TEXT} ${C_CARD}
!insertmacro MKTEXT 440 283 345 18 ${STY_LCRP} "$FlPathDisplay" $FlPathText $FntCns11 ${C_SUB} ${C_CARD}
  ; --- row 1: FL VST3 search path ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 312 592 56 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_CARD}
  ${NSD_OnClick} $0 OnToggleFl
  !insertmacro MKCHECK 216 324 "自动登记 FL VST3 搜索路径（推荐）" 530 $CkFlBox $CkFlIn $CkFlText $FntBold12
  ${NSD_OnClick} $CkFlBox OnToggleFl
  ${NSD_OnClick} $CkFlIn OnToggleFl
  ${NSD_OnClick} $CkFlText OnToggleFl
  !insertmacro MKTEXT 240 342 530 16 ${STY_LM} "写入 plugclass=7，免去手动改注册表；卸载时自动还原该槽位" $0 $FntSmall11 ${C_SUB} ${C_CARD}
  ${NSD_OnClick} $0 OnToggleFl
  StrCpy $R0 $CkFlBox
  StrCpy $R1 $CkFlIn
  StrCpy $R2 $DoFlPath
  Call UpdateCheckBox
  ; --- row 2: migrate old version ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 369 592 56 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_CARD}
  ${NSD_OnClick} $0 OnToggleMig
  !insertmacro MKCHECK 216 381 "自动覆盖升级旧版本" 530 $CkMigBox $CkMigIn $CkMigText $FntBold12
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
  ${Else}
    StrCpy $MigrateSubText "未检测到已安装旧版本，本次为全新安装"
  ${EndIf}
  !insertmacro MKTEXT 240 399 530 16 ${STY_LM} "$MigrateSubText" $0 $FntSmall11 ${C_SUB} ${C_CARD}
  ${NSD_OnClick} $0 OnToggleMig
  StrCpy $R0 $CkMigBox
  StrCpy $R1 $CkMigIn
  StrCpy $R2 $MigrateOldEnabled
  Call UpdateCheckBox
  ${If} $DirInvalid == 1
  ${AndIf} $P2ErrorText == ""
    StrCpy $P2ErrorText "安装目录不能是盘符根目录，请输入子目录（例如 D:\VST3\Netmusic）。"
  ${EndIf}
  !insertmacro MKTEXT 203 261 594 12 ${STY_LME} "$P2ErrorText" $P2Error $FntErr10 ${C_ERR} ${C_BG}
  ; --- footer ---
  !insertmacro MKFOOT "安装目录即 Netmusic.vst3 的直接父目录" $FootNote
  ${If} $FlRunning == 1
    StrCpy $FlRunWarn $FootNote
    SetCtlColors $FootNote ${C_WARN} ${C_RAIL}
    ${NSD_SetText} $FootNote "检测到 FL Studio 正在运行：安装不会结束它，请安装完成后重启 FL 并重新扫描。"
  ${EndIf}
  !insertmacro MKSECBTN 619 455 66 33 "上一步" $P2BackOut $P2BackIn $FntBtn12S
  ${NSD_OnClick} $P2BackOut OnP2Back
  ${NSD_OnClick} $P2BackIn OnP2Back
  !insertmacro MKPRIBTN 693 455 104 33 "立即安装" $P2Install $FntBtn12B
  ${NSD_OnClick} $P2Install OnP2Install
  !insertmacro MKDRAG ""
  Call FixZOrder
  Call TransStart
  nsDialogs::Show
FunctionEnd

Function P2Leave
  StrCpy $VinCtl ""
  Call TransStop
  !insertmacro CLRPRIBTN
FunctionEnd

Function OnP2Change
  Pop $0
  StrCpy $DirUserEdited 1
FunctionEnd

Function OnP2ChangeMode
  Pop $0
  ; ignore clicks while the page-entry slide is still running (prevents double-jump)
  ${If} $TransLock == 1
    Return
  ${EndIf}
  ; wizard Back button id is 3 (NSIS internal child control id)
  SendMessage $HWNDPARENT ${WM_COMMAND} 3 0
FunctionEnd

Function OnP2Browse
  Pop $0
  ; ignore clicks while the page-entry slide is still running (prevents double-jump)
  ${If} $TransLock == 1
    Return
  ${EndIf}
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
  ; ignore clicks while the page-entry slide is still running (prevents double-jump)
  ${If} $TransLock == 1
    Return
  ${EndIf}
  ; wizard Back button id is 3 (NSIS internal child control id)
  SendMessage $HWNDPARENT ${WM_COMMAND} 3 0
FunctionEnd

Function OnP2Install
  Pop $0
  ; ignore clicks while the page-entry slide is still running (prevents double-jump)
  ${If} $TransLock == 1
    Return
  ${EndIf}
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
  !insertmacro CLRPRIBTN
  StrCpy $DispPct 0
  StrCpy $TransLock 0
  StrCpy $TransStep 0
  StrCpy $CurPage 3
  StrCpy $RailActive 3
  StrCpy $HPage ""
  StrCpy $P3Pct ""
  StrCpy $P3Stage ""
  StrCpy $P3Fill ""
  StrCpy $P3Err ""
  StrCpy $P3Tag1 ""
  StrCpy $P3Tag2 ""
  StrCpy $P3Tag3 ""
  StrCpy $P3Tag4 ""
  StrCpy $P3Note1 ""
  StrCpy $P3Note2 ""
  StrCpy $P3Note3 ""
  StrCpy $P3Note4 ""
  StrCpy $ModeTag ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  !insertmacro MKTOPBAR "" "安装程序"
  Call BuildRail
  Call SetModeTagText
  !insertmacro MKKICK "03 // WRITING FILES"
  !insertmacro MKMODETAG
  !insertmacro MKTEXT 203 90 594 25 ${STY_L} "正在写入插件" $0 $FntH18 ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 203 118 594 18 ${STY_LM} "正在复制自包含插件文件，请稍候…" $P3Stage $FntSmall ${C_SUB} ${C_BG}
  !insertmacro MKTEXT 203 166 46 22 ${STY_LM} "正在复制" $0 $FntSmall ${C_SUB} ${C_BG}
  !insertmacro MKTEXT 255 166 340 22 ${STY_LM} "beat_this_small0.onnx" $0 $FntCns12 ${C_SUB} ${C_BG}
!insertmacro MKTEXT 637 146 160 44 ${STY_LCR} "0%" $P3Pct $FntPct36 ${C_TEXT} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 200 594 4 "" $P3Track
  SetCtlColors $P3Track ${C_ACTIVE} ${C_ACTIVE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 200 4 4 "" $P3Fill
  SetCtlColors $P3Fill ${C_ACCENT} ${C_ACCENT}
  ; --- log card ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 218 594 127 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 219 592 125 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_CARD}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 249 592 1 "" $0
  SetCtlColors $0 ${C_DIV2} ${C_DIV2}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 281 592 1 "" $0
  SetCtlColors $0 ${C_DIV2} ${C_DIV2}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 312 592 1 "" $0
  SetCtlColors $0 ${C_DIV2} ${C_DIV2}
  !insertmacro MKTEXT 215 226 34 17 ${STY_LM} "[--]" $P3Tag1 $FntCns11 ${C_DIM} ${C_CARD}
  !insertmacro MKTEXT 259 226 400 17 ${STY_LME} "卸载旧版本 ${T_APP_VERSION} 并清理旧卸载项" $P3Text1 $FntSmall11 ${C_SUB} ${C_CARD}
  !insertmacro MKTEXT 620 226 165 17 ${STY_LCR} "Inno → NSIS" $P3Note1 $FntSmall11 ${C_DIM} ${C_CARD}
  !insertmacro MKTEXT 215 257 34 17 ${STY_LM} "[--]" $P3Tag2 $FntCns11 ${C_DIM} ${C_CARD}
  !insertmacro MKTEXT 259 257 400 17 ${STY_LME} "写入插件主体与 onnxruntime.dll" $P3Text2 $FntSmall11 ${C_SUB} ${C_CARD}
  !insertmacro MKTEXT 620 257 165 17 ${STY_LCR} "bundle 自包含" $P3Note2 $FntSmall11 ${C_DIM} ${C_CARD}
  !insertmacro MKTEXT 215 289 34 17 ${STY_LM} "[--]" $P3Tag3 $FntCns11 ${C_DIM} ${C_CARD}
  !insertmacro MKTEXT 259 289 400 17 ${STY_LME} "复制本地分析模型与许可文件" $P3Text3 $FntSmall11 ${C_SUB} ${C_CARD}
  !insertmacro MKTEXT 620 289 165 17 ${STY_LCR} "Contents\Resources" $P3Note3 $FntCns11 ${C_DIM} ${C_CARD}
  !insertmacro MKTEXT 215 320 34 17 ${STY_LM} "[--]" $P3Tag4 $FntCns11 ${C_DIM} ${C_CARD}
  !insertmacro MKTEXT 259 320 400 17 ${STY_LME} "登记 FL VST3 搜索路径（plugclass=7）" $P3Text4 $FntSmall11 ${C_SUB} ${C_CARD}
  !insertmacro MKTEXT 620 320 165 17 ${STY_LCR} "HKCU · 可回滚" $P3Note4 $FntSmall11 ${C_DIM} ${C_CARD}
  !insertmacro MKFOOT "安装期间请保持 FL Studio 关闭" $FootNote
  !insertmacro MKDISBTN 693 455 104 33 "正在安装…" $P3Close $FntBtn12B
  StrCpy $StageText ""
  StrCpy $P3Started 0
  !insertmacro MKDRAG ""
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
  StrCpy $VinCtl ""
  ${NSD_KillTimer} P3Tick
  !insertmacro CLRPRIBTN
FunctionEnd

; ---------------------------------------------------------------------------
; 04 安装完成
; ---------------------------------------------------------------------------
Function P4Create
  !insertmacro CLRPRIBTN
  StrCpy $CurPage 4
  StrCpy $RailActive 4
  StrCpy $HPage ""
  StrCpy $P4CkBox ""
  StrCpy $P4Ready ""
  StrCpy $ModeTag ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  !insertmacro MKTOPBAR "" "安装程序"
  Call BuildRail
  Call SetModeTagText
  !insertmacro MKKICK "04 // READY TO USE"
  !insertmacro MKMODETAG
  ${If} $InstallFailed == 1
    !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 93 6 6 "" $P4Led
    SetCtlColors $P4Led ${C_ERR} ${C_ERR}
    !insertmacro MKTEXT 217 88 120 17 ${STY_LM} "ERROR" $P4Ready $FntCns11B ${C_ERR} ${C_BG}
    !insertmacro MKTEXT 203 112 594 25 ${STY_L} "安装未完成" $P4Title $FntH18 ${C_TEXT} ${C_BG}
    !insertmacro MKTEXT 203 140 594 40 ${STY_L} "$InstallErrText" $P4Sub $FntSmall ${C_ERR} ${C_BG}
    !insertmacro MKTEXT 203 190 594 50 ${STY_L} "未写入的载荷不会残留；若目录中存在旧版，请先处理占用文件或权限问题后重新运行安装程序。可在 %LOCALAPPDATA%\NetmusicVST 中查看运行日志。" $0 $FntSmall11 ${C_SUB} ${C_BG}
    !insertmacro MKFOOT "安装失败：请关闭占用文件的程序（例如 FL Studio）后重试。" $FootNote
    !insertmacro MKPRIBTN 693 455 104 33 "关闭" $P4Finish $FntBtn12B
    ${NSD_OnClick} $P4Finish OnP4CloseError
    !insertmacro MKDRAG ""
    Call FixZOrder
  Call TransStart
    nsDialogs::Show
    Return
  ${EndIf}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 93 6 6 "" $P4Led
  SetCtlColors $P4Led ${C_OK} ${C_OK}
  !insertmacro MKTEXT 217 88 120 17 ${STY_LM} "READY" $P4Ready $FntCns11B ${C_OK} ${C_BG}
  !insertmacro MKTEXT 203 112 594 25 ${STY_L} "安装完成" $P4Title $FntH18 ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 203 140 594 18 ${STY_L} "插件、模型与运行库已全部就位；打开 FL 后点击 Find more plugins 即可扫描到。" $P4Sub $FntSmall ${C_SUB} ${C_BG}
  ; --- KV card ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 172 594 106 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 173 592 104 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_CARD}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 207 592 1 "" $0
  SetCtlColors $0 ${C_LINE2} ${C_LINE2}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 242 592 1 "" $0
  SetCtlColors $0 ${C_LINE2} ${C_LINE2}
  !insertmacro MKTEXT 216 181 120 18 ${STY_LM} "安装目录" $0 $FntSmall ${C_SUB} ${C_CARD}
  !insertmacro MKTEXT 300 182 484 18 ${STY_LCRP} "$INSTDIR" $P4ValDir $FntCns11 ${C_TEXT} ${C_CARD}
  !insertmacro MKTEXT 216 216 140 18 ${STY_LM} "FL 搜索路径" $0 $FntSmall ${C_SUB} ${C_CARD}
  StrCpy $R0 "未开启（/NOFLPATH=1 或已取消勾选）"
  ${If} $FlFinalMode != 0
    StrCpy $R0 "$FlResultText（槽位 $FlFinalSlot · plugclass=7）"
  ${EndIf}
  !insertmacro MKTEXT 300 216 484 18 ${STY_LCR} "$R0" $P4ValFl $FntSmall ${C_TEXT} ${C_CARD}
  !insertmacro MKTEXT 216 251 140 18 ${STY_LM} "旧版处理" $0 $FntSmall ${C_SUB} ${C_CARD}
  !insertmacro MKTEXT 300 251 484 18 ${STY_LCR} "$OldResultText" $P4ValOld $FntSmall ${C_TEXT} ${C_CARD}
  ; --- launch FL checkbox row ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 290 594 40 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 291 592 38 "" $P4CkRow
  SetCtlColors $P4CkRow ${C_TEXT} ${C_CARD}
  !insertmacro MKCHECK 216 303 "完成后启动 FL Studio" 530 $P4CkBox $P4CkIn $P4CkText $FntBold12
  StrCpy $LaunchFlAfter 0
  ${If} $FlDetected == 1
    StrCpy $LaunchFlAfter 1
    ${NSD_OnClick} $P4CkRow OnToggleRunFl
    ${NSD_OnClick} $P4CkBox OnToggleRunFl
    ${NSD_OnClick} $P4CkIn OnToggleRunFl
    ${NSD_OnClick} $P4CkText OnToggleRunFl
    StrCpy $R0 $P4CkBox
    StrCpy $R1 $P4CkIn
    StrCpy $R2 1
    Call UpdateCheckBox
  ${Else}
    SetCtlColors $P4CkBox ${C_STRONG} ${C_STRONG}
    SetCtlColors $P4CkIn ${C_DIM} ${C_GROOVE}
    SetCtlColors $P4CkText ${C_DIM} ${C_CARD}
    ${NSD_SetText} $P4CkText "完成后启动 FL Studio（未检测到 FL Studio）"
  ${EndIf}
  !insertmacro MKFOOT "登录配置与缓存独立保存在数据目录，不被卸载清除" $FootNote
  !insertmacro MKPRIBTN 693 455 104 33 "完成" $P4Finish $FntBtn12B
  ${NSD_OnClick} $P4Finish OnP4Finish
  !insertmacro MKDRAG ""
  Call FixZOrder
  Call TransStart
  nsDialogs::Show
FunctionEnd

Function P4Leave
  StrCpy $VinCtl ""
  Call TransStop
  !insertmacro CLRPRIBTN
FunctionEnd

Function OnToggleRunFl
  Pop $0
  ${If} $FlDetected != 1
    Return
  ${EndIf}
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
  ; ignore clicks while the page-entry slide is still running (prevents double-jump)
  ${If} $TransLock == 1
    Return
  ${EndIf}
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
  ; ignore clicks while the page-entry slide is still running (prevents double-jump)
  ${If} $TransLock == 1
    Return
  ${EndIf}
  StrCpy $0 "event=close-error exitcode=5"
  Call LogLine
  SetErrorLevel 5
  SendMessage $HWNDPARENT ${WM_CLOSE} 0 0
FunctionEnd

Function OnTbClose
  Pop $0
  ; files are being written on page 03: closing is not allowed there
  ${If} $CurPage == 3
    Return
  ${EndIf}
  ${If} $CurPage == 4
    ${If} $InstallFailed == 1
      StrCpy $0 "event=close-error exitcode=5"
      Call LogLine
      SetErrorLevel 5
      SendMessage $HWNDPARENT ${WM_CLOSE} 0 0
      Return
    ${EndIf}
    ; successful finish: closing via the top-bar X never launches FL Studio and exits 0
    SetErrorLevel 0
    SendMessage $HWNDPARENT ${WM_CLOSE} 0 0
    Return
  ${EndIf}
  SetErrorLevel 1223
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
!insertmacro GEN_DRAG "un."
!insertmacro GEN_ANIM "un."
!insertmacro GEN_GUIINIT "un."

UninstPage custom un.U1Create un.U1Leave
UninstPage custom un.U2Create un.U2Leave
UninstPage custom un.U3Create un.U3Leave

Function un.onInit
  SetRegView 64
  Call un.ParseCmdLine
  Call un.ValidateParams
  StrCpy $FinalExitCode 0
  UserInfo::GetAccountType
  Pop $0
  StrCpy $IsElevated 0
  ${If} $0 == "Admin"
    StrCpy $IsElevated 1
  ${EndIf}
  ; sandbox-only elevation dry run: evaluate the real flag logic + parameter builder,
  ; write should/params/mode to /UELEVDRY=<file> and quit without touching anything
  ${If} $Sandbox == 1
  ${AndIf} $DryRunFile != ""
    Call un.DoElevationDryRun
  ${EndIf}
  StrCpy $RailUninst 1
  StrCpy $CurPage 0
  StrCpy $RailActive 0
  StrCpy $LogBomDone 0
  StrCpy $HPage ""
  StrCpy $U1Confirm ""
  StrCpy $U2Fill ""
  StrCpy $U2Pct ""
  StrCpy $U3Finish ""
  StrCpy $U1LockNote ""
  StrCpy $U1RetryOut ""
  StrCpy $U1RetryIn ""
  StrCpy $UnCkBox ""
  StrCpy $UnCkIn ""
  StrCpy $UnCkText ""
  StrCpy $SmPath ""
  StrCpy $SmDir ""
  StrCpy $DataDirMeta ""
  StrCpy $DataDirClean ""
  StrCpy $CleanDataDone 0
  StrCpy $UnShouldElev 0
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
  ; Issue #28: AllUsers / system-directory uninstalls re-launch themselves elevated.
  ; Sandbox runs never elevate (sandbox keys live in HKCU and never touch HKLM).
  Call un.ComputeElevateFlags
  Call un.EvalElevate
  StrCpy $UnShouldElev $R2
  ${If} $Sandbox == 0
  ${AndIf} $UnShouldElev == 1
    Call un.DoElevateAndQuit
  ${EndIf}
  InitPluginsDir
  SetOutPath $PLUGINSDIR
  File "${T_ASSETS_DIR}\rail-vinyl.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f0.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f1.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f2.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f3.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f4.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f5.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f6.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f7.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f8.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f9.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f10.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f11.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f12.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f13.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f14.bmp"
  File "${T_ASSETS_DIR}\rail-vinyl-f15.bmp"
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
  ; Issue #28 metadata: Start Menu shortcut path and sandbox data dir (if any)
  !insertmacro READ_UNINSTALL_VAL "NetmusicSmPath" $SmPath
  !insertmacro READ_UNINSTALL_VAL "NetmusicSmDir" $SmDir
  ${If} $Sandbox == 1
    StrCpy $R0 ""
    !insertmacro READ_UNINSTALL_VAL "NetmusicDataDir" $R0
    ${If} $R0 != ""
      Call un.NormalizeDir
      StrCpy $DataDirMeta $R2
    ${EndIf}
  ${EndIf}
  StrCpy $0 "event=uninit dir=$INSTDIR key=$UninstallKey hive=$UseHklm sandbox=$Sandbox flmode=$FlMode flslot=$FlSlot sm=$SmPath clean=$CleanUserData"
  Call un.LogLine
FunctionEnd

Function un.onGUIInit
  Call un.InitGuiCommon
FunctionEnd

Function un.onGUIEnd
  Call un.VinylFree
FunctionEnd

; ---------------------------------------------------------------------------
; Issue #28: uninstaller elevation, Start Menu cleanup, optional data cleanup,
; host-file lock gate and the U1 checkbox helpers.
; ---------------------------------------------------------------------------
Function un.WriteExitCodeFile
  ; mirror the final uninstall exit code to an elevated silent parent
  ${If} $ExitCodeFile == ""
    Return
  ${EndIf}
  FileOpen $9 "$ExitCodeFile" w
  ${If} $9 != ""
    FileWrite $9 "$FinalExitCode"
    FileClose $9
  ${EndIf}
FunctionEnd

Function un.EvalElevate
  ; pure flag evaluation -> $R2 = 1 when the uninstaller must re-launch itself elevated
  ; inputs: $EvUseHklm $EvIsElevated $EvSandbox $EvChild $EvDirWritable
  StrCpy $R2 0
  ${If} $EvSandbox == 1
    Return
  ${EndIf}
  ${If} $EvChild == 1
    Return
  ${EndIf}
  ${If} $EvIsElevated == 1
    Return
  ${EndIf}
  ${If} $EvUseHklm == 1
    StrCpy $R2 1
    Return
  ${EndIf}
  ${If} $EvDirWritable == 0
    StrCpy $R2 1
  ${EndIf}
FunctionEnd

Function un.IsSystemInstallDir
  ; -> $R2 = 1 when $INSTDIR lies inside Program Files / Common Files / Windows / ProgramData
  StrCpy $R2 0
  StrCpy $R0 $INSTDIR
  StrCpy $R1 "$PROGRAMFILES64"
  Call un.PathIsUnder
  ${If} $R2 == 1
    Return
  ${EndIf}
  StrCpy $R0 $INSTDIR
  StrCpy $R1 "$PROGRAMFILES"
  Call un.PathIsUnder
  ${If} $R2 == 1
    Return
  ${EndIf}
  StrCpy $R0 $INSTDIR
  StrCpy $R1 "$COMMONFILES64"
  Call un.PathIsUnder
  ${If} $R2 == 1
    Return
  ${EndIf}
  StrCpy $R0 $INSTDIR
  StrCpy $R1 "$COMMONFILES"
  Call un.PathIsUnder
  ${If} $R2 == 1
    Return
  ${EndIf}
  StrCpy $R0 $INSTDIR
  StrCpy $R1 "$WINDIR"
  Call un.PathIsUnder
  ${If} $R2 == 1
    Return
  ${EndIf}
  ReadEnvStr $R1 "PROGRAMDATA"
  ${If} $R1 != ""
    StrCpy $R0 $INSTDIR
    Call un.PathIsUnder
  ${EndIf}
FunctionEnd

Function un.CheckDirWritable
  ; -> $R2 = 1 writable / 0 not writable; a missing $INSTDIR gives no signal (treated as 1)
  StrCpy $R2 1
  ${IfNot} ${FileExists} "$INSTDIR\*.*"
    Return
  ${EndIf}
  System::Call 'kernel32::GetTickCount() i .r0'
  StrCpy $R3 "$INSTDIR\.nm-un-w-$0.tmp"
  Delete "$R3"
  FileOpen $9 "$R3" w
  ${If} $9 == ""
    StrCpy $R2 0
    Return
  ${EndIf}
  FileWrite $9 "w"
  FileClose $9
  Delete "$R3"
FunctionEnd

Function un.ComputeElevateFlags
  StrCpy $EvUseHklm $UseHklm
  StrCpy $EvIsElevated $IsElevated
  StrCpy $EvSandbox $Sandbox
  StrCpy $EvChild $ElevatedChild
  StrCpy $EvDirWritable 1
  ${If} $Sandbox == 0
  ${AndIf} $ElevatedChild == 0
  ${AndIf} $IsElevated == 0
  ${AndIf} $UseHklm == 0
    Call un.IsSystemInstallDir
    ${If} $R2 == 1
      Call un.CheckDirWritable
      StrCpy $EvDirWritable $R2
    ${EndIf}
  ${EndIf}
FunctionEnd

Function un.BuildElevateParams
  ; Builds the elevated-child command line.
  ; Output: $R2 = parameter string, $R3 = exit-code file path (silent mode only).
  ; Clobbers $R1..$R9. Never rewrites sandbox keys to production keys.
  StrCpy $R2 ""
  StrCpy $R3 ""
  StrCpy $R4 "/CURRENTUSER"
  ${If} $ModeExplicit == 2
    StrCpy $R4 "/ALLUSERS"
  ${ElseIf} $ModeExplicit == 1
    StrCpy $R4 "/CURRENTUSER"
  ${ElseIf} $UseHklm == 1
    StrCpy $R4 "/ALLUSERS"
  ${EndIf}
  StrCpy $R2 "$R4 /ELEVATEDCHILD"
  ${If} ${Silent}
    System::Call 'kernel32::GetTickCount() i .R5'
    System::Call 'kernel32::GetCurrentProcessId() i .R6'
    StrCpy $R3 "$TEMP\netmusic-un-elev-$R5-$R6.txt"
    StrCpy $R2 "$R2 /S /EXITCODEFILE=$\"$R3$\""
  ${EndIf}
  ${If} $Sandbox == 1
    StrCpy $R2 "$R2 /UNINSTALLSUBKEY=$CurrentName"
    ${If} $PrevSubKeyArg != ""
      StrCpy $R2 "$R2 /PREVSUBKEY=$PrevSubKeyArg"
    ${EndIf}
    ${If} $FlRegKeyArg != ""
      StrCpy $R2 "$R2 /FLREGKEY=$FlRegKeyArg"
    ${EndIf}
  ${EndIf}
  ${If} $LogPath != ""
    ; skip a log path that could break the parameter quoting
    StrCpy $R9 $R2
    StrCpy $R0 $LogPath
    StrCpy $R1 $\"
    Call un.StrContains
    StrCpy $R8 $R2
    StrCpy $R2 $R9
    ${If} $R8 == 0
      StrCpy $R2 "$R2 /LOG=$\"$LogPath$\""
    ${EndIf}
  ${EndIf}
  ${If} $WaitPid != ""
    StrCpy $R2 "$R2 /WAIT_PID=$WaitPid"
  ${EndIf}
FunctionEnd

Function un.DoElevateAndQuit
  ; Re-launch the on-disk Uninstall.exe elevated. The running process may be the NSIS
  ; self-copy under $TEMP, which disappears when this parent exits, so prefer the real
  ; uninstaller path and fall back to $EXEPATH only when it is gone.
  StrCpy $UnElevExe "$INSTDIR\Uninstall.exe"
  ${IfNot} ${FileExists} "$UnElevExe"
    StrCpy $UnElevExe "$EXEPATH"
  ${EndIf}
  Call un.BuildElevateParams
  StrCpy $UnElevParams $R2
  StrCpy $UnElevRc $R3
  ${If} ${Silent}
    StrCpy $0 "event=un-elev silent=1 exe=$UnElevExe"
  ${Else}
    StrCpy $0 "event=un-elev silent=0 exe=$UnElevExe"
  ${EndIf}
  Call un.LogLine
  ${If} ${Silent}
    ; silent: launch the elevated child and mirror its real exit code via the file
    Delete "$UnElevRc"
    System::Call 'shell32::ShellExecuteW(p 0, w "runas", w "$UnElevExe", w "$UnElevParams", p 0, i 1) p .R5'
    ${If} $R5 <= 32
      Delete "$UnElevRc"
      SetErrorLevel 1223
      Quit
    ${EndIf}
    StrCpy $R6 0
    ${Do}
      Sleep 300
      ${If} ${FileExists} "$UnElevRc"
        FileOpen $9 "$UnElevRc" r
        FileRead $9 $R7
        FileClose $9
        ${If} $R7 != ""
          ${ExitDo}
        ${EndIf}
      ${EndIf}
      IntOp $R6 $R6 + 1
      ${If} $R6 > 2000
        Delete "$UnElevRc"
        SetErrorLevel 1460
        Quit
      ${EndIf}
    ${Loop}
    Delete "$UnElevRc"
    IntOp $R8 $R7 + 0
    SetErrorLevel $R8
    Quit
  ${EndIf}
  ; GUI handoff: exit 0 once the elevated uninstall window has been launched; the
  ; user finishes the confirmation in that window (UAC cancel / failure -> 1223)
  System::Call 'shell32::ShellExecuteW(p 0, w "runas", w "$UnElevExe", w "$UnElevParams", p 0, i 1) p .R5'
  ${If} $R5 <= 32
    SetErrorLevel 1223
    Quit
  ${EndIf}
  SetErrorLevel 0
  Quit
FunctionEnd

Function un.DoElevationDryRun
  ; sandbox-only: simulate flags from /UESIM=<comma list>, run the real EvalElevate and
  ; BuildElevateParams, write should/params/mode to /UELEVDRY=<file> and quit.
  ; Never launches anything and never touches the registry or the filesystem tree.
  StrCpy $UseHklm 0
  StrCpy $InstallMode 0
  ${If} $ModeExplicit == 2
    StrCpy $UseHklm 1
    StrCpy $InstallMode 1
  ${EndIf}
  StrCpy $EvUseHklm $UseHklm
  StrCpy $EvIsElevated 0
  StrCpy $EvSandbox 0
  StrCpy $EvChild $ElevatedChild
  StrCpy $EvDirWritable 1
  StrCpy $R0 $SimFlags
  ${Do}
    ${If} $R0 == ""
      ${ExitDo}
    ${EndIf}
    StrCpy $R1 ""
    ${Do}
      StrCpy $R3 $R0 1
      ${If} $R3 == ""
      ${OrIf} $R3 == ","
        ${ExitDo}
      ${EndIf}
      StrCpy $R1 $R1$R3
      StrCpy $R0 $R0 "" 1
    ${Loop}
    StrCpy $R3 $R0 1
    ${If} $R3 == ","
      StrCpy $R0 $R0 "" 1
    ${EndIf}
    ${If} $R1 == "hklm"
      StrCpy $EvUseHklm 1
      StrCpy $UseHklm 1
      StrCpy $InstallMode 1
    ${ElseIf} $R1 == "admin"
      StrCpy $EvIsElevated 1
    ${ElseIf} $R1 == "sandbox"
      StrCpy $EvSandbox 1
    ${ElseIf} $R1 == "child"
      StrCpy $EvChild 1
    ${ElseIf} $R1 == "dirro"
      StrCpy $EvDirWritable 0
    ${EndIf}
  ${Loop}
  Call un.EvalElevate
  StrCpy $UnShouldElev $R2
  Call un.BuildElevateParams
  StrCpy $UnElevParams $R2
  FileOpen $9 "$DryRunFile" w
  ${If} $9 == ""
    SetErrorLevel 87
    Quit
  ${EndIf}
  FileWrite $9 "should=$UnShouldElev$\r$\n"
  FileWrite $9 "params=$UnElevParams$\r$\n"
  StrCpy $R1 "CURRENTUSER"
  ${If} $UseHklm == 1
    StrCpy $R1 "ALLUSERS"
  ${EndIf}
  FileWrite $9 "mode=$R1$\r$\n"
  FileClose $9
  SetErrorLevel 0
  Quit
FunctionEnd

Function un.CleanShortcut
  ; Remove only the exact uninstall shortcut this install recorded (fixed file name
  ; suffix) and then remove the dedicated Netmusic folder only when it is empty
  ; (non-recursive RMDir: never touches other Start Menu entries).
  ${If} $SmPath == ""
    Return
  ${EndIf}
  StrCpy $R8 "\卸载 Netmusic VST3.lnk"
  StrLen $R9 $R8
  StrLen $R1 $SmPath
  ${If} $R1 <= $R9
    StrCpy $0 "event=shortcut cleanup skipped reason=path"
    Call un.LogLine
    Return
  ${EndIf}
  IntOp $R7 $R9 * -1
  StrCpy $R2 $SmPath "" $R7
  ${If} $R2 != $R8
    StrCpy $0 "event=shortcut cleanup skipped reason=suffix"
    Call un.LogLine
    Return
  ${EndIf}
  ${IfNot} ${FileExists} "$SmPath"
    StrCpy $0 "event=shortcut cleanup absent"
    Call un.LogLine
    Return
  ${EndIf}
  Delete "$SmPath"
  ${If} ${FileExists} "$SmPath"
    StrCpy $0 "event=shortcut cleanup failed path=$SmPath"
    Call un.LogLine
    Return
  ${EndIf}
  IntOp $R5 $R1 - $R9
  StrCpy $R6 $SmPath $R5
  StrCpy $R8 "\Netmusic"
  StrLen $R9 $R8
  StrLen $R1 $R6
  ${If} $R1 > $R9
    IntOp $R7 $R9 * -1
    StrCpy $R2 $R6 "" $R7
    ${If} $R2 == $R8
      RMDir "$R6"
    ${EndIf}
  ${EndIf}
  StrCpy $0 "event=shortcut removed path=$SmPath"
  Call un.LogLine
FunctionEnd

Function un.CleanUserDataDir
  ; Optional "also remove personal settings and cache" (default OFF). Only the four
  ; documented items are removed and the data directory itself is only removed
  ; non-recursively when empty, so user files placed there survive.
  StrCpy $CleanDataDone 0
  ${If} $CleanUserData != 1
    Return
  ${EndIf}
  StrCpy $DataDirClean ""
  ${If} $Sandbox == 1
    ; sandbox: only the recorded / command-line test directory, never the real one
    ${If} $DataDirMeta != ""
    ${AndIf} $DataDirArg != ""
      StrCpy $R0 $DataDirArg
      Call un.NormalizeDir
      StrCpy $R5 $R2
      ${If} $R5 != $DataDirMeta
        StrCpy $0 "event=data-clean skipped reason=datadir-mismatch"
        Call un.LogLine
        Return
      ${EndIf}
    ${EndIf}
    ${If} $DataDirMeta != ""
      StrCpy $DataDirClean $DataDirMeta
    ${ElseIf} $DataDirArg != ""
      StrCpy $R0 $DataDirArg
      Call un.NormalizeDir
      StrCpy $DataDirClean $R2
    ${EndIf}
  ${Else}
    StrCpy $DataDirClean "$LOCALAPPDATA\NetmusicVST"
  ${EndIf}
  ${If} $DataDirClean == ""
    Return
  ${EndIf}
  StrCpy $R0 $DataDirClean
  Call un.NormalizeDir
  StrCpy $DataDirClean $R2
  StrCpy $R0 $DataDirClean
  Call un.IsDriveRoot
  ${If} $R2 == 1
    StrCpy $0 "event=data-clean skipped reason=drive-root"
    Call un.LogLine
    Return
  ${EndIf}
  ${If} $Sandbox == 1
    ; hard guards: never the real data dir, never inside it, never its parent
    StrCpy $R0 $DataDirClean
    StrCpy $R1 "$LOCALAPPDATA\NetmusicVST"
    Call un.PathIsUnder
    ${If} $R2 == 1
      StrCpy $0 "event=data-clean skipped reason=real-data-dir"
      Call un.LogLine
      Return
    ${EndIf}
    StrCpy $R0 "$LOCALAPPDATA\NetmusicVST"
    StrCpy $R1 $DataDirClean
    Call un.PathIsUnder
    ${If} $R2 == 1
      StrCpy $0 "event=data-clean skipped reason=real-data-parent"
      Call un.LogLine
      Return
    ${EndIf}
  ${EndIf}
  StrCpy $R8 $DataDirClean
  StrCpy $R0 "$LOCALAPPDATA"
  Call un.NormalizeDir
  ${If} $R8 == $R2
    Return
  ${EndIf}
  StrCpy $R0 "$TEMP"
  Call un.NormalizeDir
  ${If} $R8 == $R2
    Return
  ${EndIf}
  ReadEnvStr $R1 "USERPROFILE"
  ${If} $R1 != ""
    StrCpy $R0 $R1
    Call un.NormalizeDir
    ${If} $R8 == $R2
      Return
    ${EndIf}
  ${EndIf}
  ; only the documented fixed items; the root itself is removed non-recursively
  Delete "$DataDirClean\config.json"
  Delete "$DataDirClean\config.json.corrupt-*"
  RMDir /r "$DataDirClean\cache"
  RMDir /r "$DataDirClean\logs"
  RMDir /r "$DataDirClean\updates"
  RMDir "$DataDirClean"
  StrCpy $CleanDataDone 1
  ${If} ${FileExists} "$DataDirClean\config.json"
    StrCpy $CleanDataDone 0
  ${EndIf}
  ${If} ${FileExists} "$DataDirClean\cache\*.*"
    StrCpy $CleanDataDone 0
  ${EndIf}
  ${If} ${FileExists} "$DataDirClean\logs\*.*"
    StrCpy $CleanDataDone 0
  ${EndIf}
  ${If} ${FileExists} "$DataDirClean\updates\*.*"
    StrCpy $CleanDataDone 0
  ${EndIf}
  StrCpy $0 "event=data-clean dir=$DataDirClean done=$CleanDataDone"
  Call un.LogLine
FunctionEnd

Function un.CheckPluginLocked
  ; -> $R2 = 1 when the installed plugin DLL exists and cannot be opened exclusively
  ; (a running FL Studio holding the plugin keeps the file open with sharing enabled,
  ; so an exclusive open fails). Nothing is ever killed or modified.
  StrCpy $R2 0
  StrCpy $R3 "$INSTDIR\Netmusic.vst3\Contents\x86_64-win\Netmusic.vst3"
  ${IfNot} ${FileExists} "$R3"
    Return
  ${EndIf}
  System::Call 'kernel32::CreateFileW(w "$R3", i 0x80000000, i 0, p 0, i 3, i 0x80, p 0) p .R4'
  ${If} $R4 < 1
    StrCpy $R2 1
  ${Else}
    System::Call 'kernel32::CloseHandle(p $R4)'
  ${EndIf}
FunctionEnd

Function un.UpdateCheckBox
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

Function un.ShowLockNote
  ; $R0 = 1 show the host/file lock warning, 0 clear it
  ${If} $U1LockNote == ""
    Return
  ${EndIf}
  ${If} $R0 == 1
    ${NSD_SetText} $U1LockNote "检测到 FL Studio 正在运行或插件文件被占用。请先保存工程并关闭 FL Studio 后重试（本程序不会强制结束 FL）。"
  ${Else}
    ${NSD_SetText} $U1LockNote ""
  ${EndIf}
  System::Call 'user32::InvalidateRect(p $U1LockNote, p 0, i 1)'
  System::Call 'user32::UpdateWindow(p $U1LockNote)'
FunctionEnd

Function un.TryStartUninstall
  ${If} $TransLock == 1
    Return
  ${EndIf}
  Call un.CheckPluginLocked
  ${If} $R2 == 1
    StrCpy $R0 1
    Call un.ShowLockNote
    StrCpy $0 "event=uninstall-blocked reason=file-locked"
    Call un.LogLine
    Return
  ${EndIf}
  StrCpy $R0 0
  Call un.ShowLockNote
  SendMessage $HWNDPARENT ${WM_COMMAND} 1 0
FunctionEnd

Function un.OnU1Confirm
  Pop $0
  Call un.TryStartUninstall
FunctionEnd

Function un.OnU1Recheck
  Pop $0
  ${If} $TransLock == 1
    Return
  ${EndIf}
  Call un.CheckPluginLocked
  ${If} $R2 == 1
    StrCpy $R0 1
    Call un.ShowLockNote
    StrCpy $0 "event=uninstall-recheck locked=1"
    Call un.LogLine
    Return
  ${EndIf}
  StrCpy $R0 0
  Call un.ShowLockNote
  StrCpy $0 "event=uninstall-recheck locked=0"
  Call un.LogLine
  SendMessage $HWNDPARENT ${WM_COMMAND} 1 0
FunctionEnd

Function un.OnToggleCleanUserData
  Pop $0
  ${If} $CleanUserData == 1
    StrCpy $CleanUserData 0
  ${Else}
    StrCpy $CleanUserData 1
  ${EndIf}
  StrCpy $R0 $UnCkBox
  StrCpy $R1 $UnCkIn
  StrCpy $R2 $CleanUserData
  Call un.UpdateCheckBox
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
  ${IfNot} ${Silent}
  ${AndIf} $U2Pct != ""
    ${If} $DispPct > $0
      StrCpy $DispPct $0
    ${EndIf}
    ${If} $DispPct < $0
      StrCpy $R5 1
      ${Do}
        IntOp $R6 $0 - $DispPct
        IntOp $R6 $R6 * $R5
        IntOp $R6 $R6 / 3
        IntOp $R6 $R6 + $DispPct
        StrCpy $R0 $R6
        Call un.U2PaintPct
        Call un.VinylStep
        Sleep 10
        IntOp $R5 $R5 + 1
        ${If} $R5 > 3
          ${ExitDo}
        ${EndIf}
      ${Loop}
    ${Else}
      Call un.VinylStep
    ${EndIf}
  ${EndIf}
  StrCpy $DispPct $0
  ${If} $U2Fill != ""
    IntOp $R2 594 * $Dpi
    IntOp $R2 $R2 / 96
    IntOp $R3 $R2 * $0
    IntOp $R3 $R3 / 100
    ${If} $R3 < 1
      StrCpy $R3 1
    ${EndIf}
    IntOp $R4 4 * $Dpi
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
  ; only the three widgets that actually changed are repainted (no page-wide erase)
  ${If} $U2Stage != ""
    System::Call 'user32::InvalidateRect(p $U2Stage, p 0, i 1) i .r2'
    System::Call 'user32::UpdateWindow(p $U2Stage) i .r2'
  ${EndIf}
  ${If} $U2Pct != ""
    System::Call 'user32::InvalidateRect(p $U2Pct, p 0, i 1) i .r2'
    System::Call 'user32::UpdateWindow(p $U2Pct) i .r2'
  ${EndIf}
  ${If} $U2Fill != ""
    System::Call 'user32::InvalidateRect(p $U2Fill, p 0, i 1) i .r2'
    System::Call 'user32::UpdateWindow(p $U2Fill) i .r2'
  ${EndIf}
FunctionEnd

Function un.U2PaintPct
  ; $R0 = pct 0..100 -> repaint only the percentage label and the 4px fill bar
  StrCpy $DispPct $R0
  ${If} $U2Pct != ""
    StrCpy $R1 "$R0%"
    ${NSD_SetText} $U2Pct $R1
    System::Call 'user32::UpdateWindow(p $U2Pct) i .r2'
  ${EndIf}
  ${If} $U2Fill != ""
    IntOp $R2 594 * $Dpi
    IntOp $R2 $R2 / 96
    IntOp $R3 $R2 * $R0
    IntOp $R3 $R3 / 100
    ${If} $R3 < 1
      StrCpy $R3 1
    ${EndIf}
    IntOp $R4 4 * $Dpi
    IntOp $R4 $R4 / 96
    System::Call 'user32::SetWindowPos(p $U2Fill, p 0, i 0, i 0, i $R3, i $R4, i 0x0016)'
    System::Call 'user32::UpdateWindow(p $U2Fill) i .r2'
  ${EndIf}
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
  StrCpy $FinalExitCode 0
  StrCpy $CleanDataDone 0
  StrCpy $0 "event=uninstall-start dir=$INSTDIR clean=$CleanUserData"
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
  StrCpy $0 60
  StrCpy $1 "清理已空的目录…"
  Call un.UiSetUnProgress
  RMDir "$INSTDIR\Netmusic.vst3\Contents\Resources\licenses"
  RMDir "$INSTDIR\Netmusic.vst3\Contents\Resources"
  RMDir "$INSTDIR\Netmusic.vst3\Contents\x86_64-win"
  RMDir "$INSTDIR\Netmusic.vst3\Contents"
  RMDir "$INSTDIR\Netmusic.vst3"
  RMDir "$INSTDIR"
  StrCpy $0 74
  StrCpy $1 "清理开始菜单卸载入口…"
  Call un.UiSetUnProgress
  Call un.CleanShortcut
  ${If} $CleanUserData == 1
    StrCpy $0 84
    StrCpy $1 "清理个人设置与本地缓存…"
    Call un.UiSetUnProgress
    Call un.CleanUserDataDir
  ${EndIf}
  StrCpy $0 92
  StrCpy $1 "删除卸载注册项…"
  Call un.UiSetUnProgress
  !insertmacro DELETE_UNINSTALL_KEY
  ; honest result code: 5 when the plugin payload or the uninstall key survived
  StrCpy $FinalExitCode 0
  ${If} ${FileExists} "$INSTDIR\Netmusic.vst3\Contents\x86_64-win\Netmusic.vst3"
    StrCpy $FinalExitCode 5
  ${EndIf}
  StrCpy $R0 ""
  ClearErrors
  ${If} $UseHklm == 1
    ReadRegStr $R0 HKLM "$UninstallKey" "DisplayName"
  ${Else}
    ReadRegStr $R0 HKCU "$UninstallKey" "DisplayName"
  ${EndIf}
  ${If} $R0 != ""
    StrCpy $FinalExitCode 5
  ${EndIf}
  StrCpy $0 100
  StrCpy $1 "卸载完成"
  Call un.UiSetUnProgress
  StrCpy $0 "event=uninstall-done dir=$INSTDIR rc=$FinalExitCode clean=$CleanDataDone"
  Call un.LogLine
  ${If} $ElevatedChild == 1
    Call un.WriteExitCodeFile
  ${EndIf}
FunctionEnd

; ---------------------------------------------------------------------------
; Uninstaller page 01: confirm
; ---------------------------------------------------------------------------
Function un.U1Create
  !insertmacro CLRPRIBTN
  StrCpy $CurPage 1
  StrCpy $RailActive 1
  StrCpy $HPage ""
  StrCpy $U1Confirm ""
  StrCpy $U1LockNote ""
  StrCpy $U1RetryOut ""
  StrCpy $U1RetryIn ""
  StrCpy $UnCkBox ""
  StrCpy $UnCkIn ""
  StrCpy $UnCkText ""
  StrCpy $UnCkRow ""
  StrCpy $ModeTag ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  !insertmacro MKTOPBAR "un." "卸载程序"
  Call un.BuildRail
  StrCpy $ModeTagText "MODE: CURRENT USER"
  ${If} $UseHklm == 1
    StrCpy $ModeTagText "MODE: ALL USERS"
  ${EndIf}
  !insertmacro MKKICK "UNINSTALL // CONFIRM"
  !insertmacro MKMODETAG
  !insertmacro MKTEXT 203 90 594 25 ${STY_L} "卸载 Netmusic VST3" $U1Title $FntH18 ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 203 118 594 36 ${STY_L} "将移除以下安装目录中的程序文件，并回滚本安装登记的 FL Studio 搜索路径；随后可从「应用和功能」列表中移除本程序。" $U1Sub $FntSmall ${C_SUB} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 172 594 106 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 173 592 104 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_CARD}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 207 592 1 "" $0
  SetCtlColors $0 ${C_LINE2} ${C_LINE2}
  !insertmacro MKTEXT 216 181 120 18 ${STY_LM} "安装目录" $0 $FntSmall ${C_SUB} ${C_CARD}
!insertmacro MKTEXT 360 181 423 18 ${STY_LCRP} "$INSTDIR" $U1Dir $FntCns11 ${C_TEXT} ${C_CARD}
  !insertmacro MKTEXT 216 216 120 18 ${STY_LM} "数据保留" $0 $FntSmall ${C_SUB} ${C_CARD}
  !insertmacro MKTEXT 216 241 564 30 ${STY_L} "您的设置、网易云登录状态（config.json）、缓存（cache）、日志（logs）与更新下载缓存（updates）都保存在 %LOCALAPPDATA%\NetmusicVST，卸载不会删除它们；安装目录中您自己添加的文件与子目录也会保留。" $U1Note $FntSmall11 ${C_SUB} ${C_CARD}
  ; --- optional "also remove personal settings and cache" row (default OFF) ---
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 292 594 40 "" $UnCkRow
  SetCtlColors $UnCkRow ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 293 592 38 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_CARD}
  !insertmacro MKCHECK 216 305 "同时删除个人设置、登录状态与本地缓存（默认保留）" 540 $UnCkBox $UnCkIn $UnCkText $FntBold12
  ${NSD_OnClick} $UnCkRow un.OnToggleCleanUserData
  ${NSD_OnClick} $UnCkBox un.OnToggleCleanUserData
  ${NSD_OnClick} $UnCkIn un.OnToggleCleanUserData
  ${NSD_OnClick} $UnCkText un.OnToggleCleanUserData
  StrCpy $R0 $UnCkBox
  StrCpy $R1 $UnCkIn
  StrCpy $R2 $CleanUserData
  Call un.UpdateCheckBox
  !insertmacro MKTEXT 216 338 564 17 ${STY_LM} "勾选后将删除数据目录中的 config.json（含明文登录 Cookie）、cache、logs 与 updates；不勾选则完整保留。" $0 $FntSmall11 ${C_SUB} ${C_BG}
  ; --- host / file lock warning (empty unless FL Studio holds the plugin DLL) ---
  !insertmacro MKTEXT 216 360 564 34 ${STY_L} "" $U1LockNote $FntSmall ${C_WARN} ${C_BG}
  !insertmacro MKSECBTN 216 398 92 26 "重新检测" $U1RetryOut $U1RetryIn $FntBtn12S
  ${NSD_OnClick} $U1RetryOut un.OnU1Recheck
  ${NSD_OnClick} $U1RetryIn un.OnU1Recheck
  !insertmacro MKFOOT "卸载只删除本安装写入的文件，不会删除用户数据目录（除非勾选上方清理选项）。" $FootNote
  !insertmacro MKSECBTN 619 455 66 33 "取消" $U1CancelOut $U1CancelIn $FntBtn12S
  ${NSD_OnClick} $U1CancelOut un.OnU1Cancel
  ${NSD_OnClick} $U1CancelIn un.OnU1Cancel
  !insertmacro MKPRIBTN 693 455 104 33 "确认卸载" $U1Confirm $FntBtn12B
  ${NSD_OnClick} $U1Confirm un.OnU1Confirm
  !insertmacro MKDRAG "un."
  Call un.CheckPluginLocked
  ${If} $R2 == 1
    StrCpy $R0 1
    Call un.ShowLockNote
  ${EndIf}
  Call un.FixZOrder
  Call un.TransStart
  nsDialogs::Show
FunctionEnd

Function un.U1Leave
  StrCpy $VinCtl ""
  Call un.TransStop
  !insertmacro CLRPRIBTN
FunctionEnd

Function un.OnU1Cancel
  Pop $0
  StrCpy $0 "event=uninstall-cancelled"
  Call un.LogLine
  SetErrorLevel 1223
  ${If} $ElevatedChild == 1
    StrCpy $FinalExitCode 1223
    Call un.WriteExitCodeFile
  ${EndIf}
  SendMessage $HWNDPARENT ${WM_CLOSE} 0 0
FunctionEnd

; ---------------------------------------------------------------------------
; Uninstaller page 02: progress
; ---------------------------------------------------------------------------
Function un.U2Create
  !insertmacro CLRPRIBTN
  StrCpy $DispPct 0
  StrCpy $CurPage 2
  StrCpy $RailActive 2
  StrCpy $HPage ""
  StrCpy $U2Fill ""
  StrCpy $U2Pct ""
  StrCpy $U2StageText ""
  StrCpy $U2Stage ""
  StrCpy $ModeTag ""
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  !insertmacro MKTOPBAR "un." "卸载程序"
  Call un.BuildRail
  StrCpy $ModeTagText "MODE: CURRENT USER"
  ${If} $UseHklm == 1
    StrCpy $ModeTagText "MODE: ALL USERS"
  ${EndIf}
  !insertmacro MKKICK "UNINSTALL // REMOVING"
  !insertmacro MKMODETAG
  !insertmacro MKTEXT 203 90 594 24 ${STY_L} "正在移除" $0 $FntH18 ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 203 118 594 18 ${STY_L} "卸载期间请勿关闭窗口；完成后会自动进入卸载完成页。" $0 $FntSmall ${C_SUB} ${C_BG}
  !insertmacro MKTEXT 203 166 430 22 ${STY_LM} "准备卸载…" $U2Stage $FntSmall ${C_SUB} ${C_BG}
!insertmacro MKTEXT 600 145 197 44 ${STY_LCR} "0%" $U2Pct $FntPct36 ${C_TEXT} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 200 594 4 "" $0
  SetCtlColors $0 ${C_ACTIVE} ${C_ACTIVE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 200 4 4 "" $U2Fill
  SetCtlColors $U2Fill ${C_ACCENT} ${C_ACCENT}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 218 594 76 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 219 592 74 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_CARD}
  !insertmacro MKTEXT 216 233 564 48 ${STY_L} "正在删除程序文件并回滚搜索路径，请不要关闭窗口；完成后会自动进入卸载完成页。" $0 $FntSmall11 ${C_SUB} ${C_CARD}
  !insertmacro MKFOOT "卸载完成后即可安全删除安装目录中剩余的空白文件夹。" $FootNote
  !insertmacro MKDISBTN 693 455 104 33 "正在移除…" $0 $FntBtn12B
  StrCpy $P3Started 0
  !insertmacro MKDRAG "un."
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
  StrCpy $VinCtl ""
  ${NSD_KillTimer} un.U2Tick
  !insertmacro CLRPRIBTN
FunctionEnd

; ---------------------------------------------------------------------------
; Uninstaller page 03: done
; ---------------------------------------------------------------------------
Function un.U3Create
  !insertmacro CLRPRIBTN
  StrCpy $CurPage 3
  StrCpy $RailActive 3
  StrCpy $HPage ""
  StrCpy $U3Finish ""
  StrCpy $ModeTag ""
  StrCpy $U3Status "DONE"
  StrCpy $U3Head "卸载完成"
  StrCpy $U3SubText "已移除 Netmusic VST3 的程序文件，并回滚本安装登记的 FL Studio 搜索路径；卸载项已从系统中移除。"
  StrCpy $U3CardKey "已保留的数据"
  StrCpy $U3CardValText "%LOCALAPPDATA%\NetmusicVST"
  StrCpy $U3CardBody "config.json（含网易云登录状态）、cache、logs 与 updates 下载缓存，以及安装目录中您自己添加的文件均保留。"
  StrCpy $U3FootText "如需彻底清理，可在确认不再需要后手动删除 %LOCALAPPDATA%\NetmusicVST。"
  ${If} $FinalExitCode != 0
    StrCpy $U3Status "ERROR"
    StrCpy $U3Head "卸载未完成"
    StrCpy $U3SubText "部分文件未能移除：请关闭占用文件的程序（例如 FL Studio）后重试，或手动删除残留文件。"
    StrCpy $U3CardKey "残留位置"
    StrCpy $U3CardValText "$INSTDIR"
    StrCpy $U3CardBody "未能移除的安装文件仍位于上方目录（例如插件主文件被占用）。请先保存工程并退出 FL Studio，再重新运行卸载程序或手动删除该目录中的残留文件。"
    StrCpy $U3FootText "本程序不会强制结束 FL Studio；请先保存工程并退出后重试。"
  ${ElseIf} $CleanDataDone == 1
    StrCpy $U3CardKey "已清理的个人数据"
    ${If} $Sandbox == 1
      StrCpy $U3CardValText "$DataDirClean"
    ${Else}
      StrCpy $U3CardValText "%LOCALAPPDATA%\NetmusicVST"
    ${EndIf}
    StrCpy $U3CardBody "已按你的勾选删除 config.json（含网易云登录状态）、cache、logs 与 updates；安装目录中你自行添加的文件仍保留，数据目录中的其它自有文件也未被删除。"
    StrCpy $U3FootText "登录状态与本地缓存已按勾选清除；如需使用请重新登录。"
  ${EndIf}
  nsDialogs::Create 1018
  Pop $HPage
  ${If} $HPage == error
    Abort
  ${EndIf}
  SetCtlColors $HPage ${C_TEXT} ${C_BG}
  !insertmacro FillClient $HPage
  !insertmacro MKTOPBAR "un." "卸载程序"
  Call un.BuildRail
  StrCpy $ModeTagText "MODE: CURRENT USER"
  ${If} $UseHklm == 1
    StrCpy $ModeTagText "MODE: ALL USERS"
  ${EndIf}
  !insertmacro MKKICK "UNINSTALL // DONE"
  !insertmacro MKMODETAG
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 93 6 6 "" $U3Led
  SetCtlColors $U3Led ${C_OK} ${C_OK}
  !insertmacro MKTEXT 217 88 120 17 ${STY_LM} "DONE" $U3StatusCtl $FntCns11B ${C_OK} ${C_BG}
  ${If} $FinalExitCode != 0
    SetCtlColors $U3Led ${C_ERR} ${C_ERR}
    SetCtlColors $U3StatusCtl ${C_ERR} ${C_ERR}
    ${NSD_SetText} $U3StatusCtl "ERROR"
  ${EndIf}
  !insertmacro MKTEXT 203 112 594 25 ${STY_L} "$U3Head" $U3Title $FntH18 ${C_TEXT} ${C_BG}
  !insertmacro MKTEXT 203 140 594 18 ${STY_L} "$U3SubText" $U3Sub $FntSmall ${C_SUB} ${C_BG}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 203 172 594 106 "" $0
  SetCtlColors $0 ${C_LINE} ${C_LINE}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 173 592 104 "" $0
  SetCtlColors $0 ${C_TEXT} ${C_CARD}
  !insertmacro DipCreate ${STY_L} ${EX_NONE} 204 207 592 1 "" $0
  SetCtlColors $0 ${C_LINE2} ${C_LINE2}
  !insertmacro MKTEXT 216 181 140 18 ${STY_LM} "$U3CardKey" $0 $FntSmall ${C_SUB} ${C_CARD}
!insertmacro MKTEXT 360 181 423 18 ${STY_LCRP} "$U3CardValText" $0 $FntCns11 ${C_TEXT} ${C_CARD}
  !insertmacro MKTEXT 216 216 564 50 ${STY_L} "$U3CardBody" $0 $FntSmall11 ${C_SUB} ${C_CARD}
  !insertmacro MKFOOT "$U3FootText" $FootNote
  !insertmacro MKPRIBTN 693 455 104 33 "完成" $U3Finish $FntBtn12B
  ${NSD_OnClick} $U3Finish un.OnU3Finish
  !insertmacro MKDRAG "un."
  Call un.FixZOrder
  Call un.TransStart
  nsDialogs::Show
FunctionEnd

Function un.U3Leave
  StrCpy $VinCtl ""
  Call un.TransStop
  !insertmacro CLRPRIBTN
FunctionEnd

Function un.OnU3Finish
  Pop $0
  ; ignore clicks while the page-entry slide is still running (prevents double-jump)
  ${If} $TransLock == 1
    Return
  ${EndIf}
  ${If} $FinalExitCode != 0
    SetErrorLevel $FinalExitCode
  ${Else}
    SetErrorLevel 0
  ${EndIf}
  ${If} $ElevatedChild == 1
    Call un.WriteExitCodeFile
  ${EndIf}
  SendMessage $HWNDPARENT ${WM_COMMAND} 1 0
FunctionEnd

Function un.OnTbClose
  Pop $0
  ${If} $CurPage == 2
    Return
  ${EndIf}
  ${If} $CurPage == 1
    StrCpy $0 "event=uninstall-cancelled"
    Call un.LogLine
    SetErrorLevel 1223
    ${If} $ElevatedChild == 1
      StrCpy $FinalExitCode 1223
      Call un.WriteExitCodeFile
    ${EndIf}
    SendMessage $HWNDPARENT ${WM_CLOSE} 0 0
    Return
  ${EndIf}
  ; page 03: closing via the top-bar X exits 0 on success, mirrors a failure code otherwise
  ${If} $FinalExitCode != 0
    SetErrorLevel $FinalExitCode
  ${Else}
    SetErrorLevel 0
  ${EndIf}
  ${If} $ElevatedChild == 1
    Call un.WriteExitCodeFile
  ${EndIf}
  SendMessage $HWNDPARENT ${WM_CLOSE} 0 0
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
    ${If} $ElevatedChild == 1
      Call un.WriteExitCodeFile
    ${EndIf}
    SetErrorLevel $FinalExitCode
  ${Else}
    ${If} $ElevatedChild == 1
      Call un.WriteExitCodeFile
    ${EndIf}
  ${EndIf}
SectionEnd
