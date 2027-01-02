; Copyright (C) 2026-2027 Denis Roio, Plan B foundation
; SPDX-License-Identifier: GPL-3.0-or-later

#ifndef ProductVersion
  #error Supply ProductVersion
#endif
[Setup]
AppId={{40AD9B1C-5FC2-4366-B380-FEF825F5A75D}
AppName=PlanB Search
AppVersion={#ProductVersion}
AppPublisher=Plan B foundation
AppPublisherURL=https://github.com/LuganoPlanB/search-app
VersionInfoCompany=Plan B foundation
VersionInfoCopyright=Copyright (C) 2026-2027 Denis Roio, Plan B foundation
VersionInfoVersion={#ProductVersion}.0
VersionInfoProductVersion={#ProductVersion}
DefaultDirName={autopf}\PlanB Search
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
WizardStyle=modern
LicenseFile=..\..\LICENSE
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
DisableStartupPrompt=yes
DisableWelcomePage=no
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableFinishedPage=no
DisableReadyPage=no
ShowLanguageDialog=no
UsePreviousAppDir=yes
CloseApplications=no
RestartApplications=no
UninstallDisplayIcon={app}\bin\planb-search-app.exe
OutputBaseFilename=planb-search-app-windows-x64-setup
Compression=lzma2
SolidCompression=yes

[Messages]
WelcomeLabel1=Welcome to PlanB Search
WelcomeLabel2=Search local files and documents on this computer.%n%nCopyright (C) 2026-2027 Denis Roio, Plan B foundation%n%nFree software under the GNU General Public License, version 3 or later.%n%nPlease close PlanB Search before continuing.
LicenseLabel=PlanB Search is free software under the GNU GPL version 3 or later. Please read the license below.

[Files]
Source: "{#Payload}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\PlanB Search"; Filename: "{app}\bin\planb-search-app.exe"; WorkingDir: "{app}\bin"
Name: "{autodesktop}\PlanB Search"; Filename: "{app}\bin\planb-search-app.exe"; WorkingDir: "{app}\bin"

[Run]
Filename: "{app}\bin\planb-search-app.exe"; WorkingDir: "{app}\bin"; Description: "Launch PlanB Search"; Flags: postinstall nowait skipifsilent runasoriginaluser

[Code]
const
  AppUninstallKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{#SetupSetting("AppId")}_is1';
  LegacySearchDllHash = '5d9f8ab77721a190ceb3f8c24060aec2fe60db7183ec56bf6b069fa6c2033fee';

var
  UpgradeFrom010: Boolean;

function IsOrdinaryEntry(const Path: String): Boolean;
var
  Entry: TFindRec;
begin
  Result := False;
  if FindFirst(Path, Entry) then begin
    try
      Result := Entry.Attributes and FILE_ATTRIBUTE_REPARSE_POINT = 0;
    finally
      FindClose(Entry);
    end;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  AppPath, Key, PriorVersion, PriorLocation, LegacyDll: String;
begin
  AppPath := ExpandConstant('{app}');
  if CurStep = ssInstall then begin
    Key := ExpandConstant(AppUninstallKey);
    UpgradeFrom010 :=
      RegQueryStringValue(HKA, Key, 'DisplayVersion', PriorVersion) and (PriorVersion = '0.1.0') and
      RegQueryStringValue(HKA, Key, 'InstallLocation', PriorLocation) and
      (CompareText(PriorLocation, AddBackslash(AppPath)) = 0);
  end;

  { The old executable still needs this DLL until the new files are installed. }
  if (CurStep <> ssPostInstall) or not UpgradeFrom010 then Exit;
  LegacyDll := ExpandConstant('{app}\bin\planb-search.dll');
  if FileExists(ExpandConstant('{app}\manifest.lock')) or
     not IsOrdinaryEntry(AppPath) or not IsOrdinaryEntry(ExpandConstant('{app}\bin')) or
     not IsOrdinaryEntry(LegacyDll) or not FileExists(LegacyDll) then Exit;

  try
    if CompareText(GetSHA256OfFile(LegacyDll), LegacySearchDllHash) = 0 then begin
      if DeleteFile(LegacyDll) then
        Log('Removed the v0.1.0 app-local Search DLL')
      else
        Log('Could not remove the v0.1.0 app-local Search DLL');
    end;
  except
    Log('Could not verify the v0.1.0 app-local Search DLL');
  end;
end;
