; Inno Setup 6 script template for the Netmusic VST3 installer.
; scripts/package-release.mjs reads this file, substitutes every {{...}} placeholder (all
; interpolated values are escaped: `"` -> `""`, CR/LF, NUL and braces rejected) and writes the
; generated script into a temporary build directory that is deleted afterwards.
;
; AppId is fixed: upgrades overwrite the same installation and Windows "Apps & features" keeps a
; single entry (HKCU/HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\Netmusic.VST3.G1oow_is1).

[Setup]
AppId={{APP_ID}}
AppName={{APP_NAME}}
AppVersion={{APP_VERSION}}
AppVerName={{APP_NAME}} {{APP_VERSION}}
AppPublisher={{APP_PUBLISHER}}
AppPublisherURL={{APP_PUBLISHER_URL}}
AppComments={{APP_COMMENTS}}
VersionInfoVersion={{VERSION_QUAD}}
VersionInfoTextVersion={{APP_VERSION}}
VersionInfoProductVersion={{APP_VERSION}}
VersionInfoProductName={{APP_NAME}}
VersionInfoCompany={{APP_PUBLISHER}}
VersionInfoDescription=Netmusic VST3 Installer
DefaultDirName={code:GetDefaultDirName}
DefaultGroupName={{APP_NAME}}
DisableProgramGroupPage=yes
DisableStartupPrompt=yes
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog commandline
UsePreviousPrivileges=no
UsePreviousAppDir=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
CloseApplications=yes
RestartApplications=no
Compression=lzma2
SolidCompression=yes
OutputDir="{{OUTPUT_DIR}}"
OutputBaseFilename={{OUTPUT_BASE_FILENAME}}
InfoBeforeFile="{{INFO_BEFORE_FILE}}"
UninstallDisplayName={{UNINSTALL_DISPLAY_NAME}}
WizardStyle=modern

[Languages]
Name: "chinesesimplified"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"

[Files]
{{FILES_SECTION}}

[Code]
{ The default directory is the directory that directly contains the Netmusic.vst3 folder: a
  Netmusic subfolder of the standard VST3 directory, i.e. the machine-wide Common Files\VST3
  for an all-users (admin) install, or the per-user Common folder
  (%LOCALAPPDATA%\Programs\Common\VST3) for a current-user install. The last path segment is
  therefore the product name (Netmusic). Both pages stay editable in the wizard, and /DIR=
  overrides the install directory verbatim in silent installs (no extra Netmusic subfolder is
  appended). UsePreviousAppDir keeps an already remembered directory on upgrades. }
function GetDefaultDirName(Param: String): String;
begin
  if IsAdminInstallMode then
    Result := ExpandConstant('{commoncf}\VST3\Netmusic')
  else
    Result := ExpandConstant('{usercf}\VST3\Netmusic');
end;
