; Copyright (C) 2026-2027 Denis Roio, Plan B foundation
; SPDX-License-Identifier: GPL-3.0-or-later

#ifndef ProductVersion
  #error Supply ProductVersion
#endif
#define SdkName "planb-search-sdk-windows-x64.zip"
[Setup]
ArchiveExtraction=full
AppId={{40AD9B1C-5FC2-4366-B380-FEF825F5A75D}
AppName=PlanB Search
AppVersion={#ProductVersion}
AppPublisher=Plan B foundation
AppPublisherURL=https://github.com/LuganoPlanB/search-sdk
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
WelcomeLabel2=Search local files and documents on this computer.%n%nCopyright (C) 2026-2027 Denis Roio, Plan B foundation%n%nFree software under the GNU General Public License, version 3 or later.%n%nSetup installs the matching Search SDK if needed. Please close PlanB Search before continuing.
LicenseLabel=PlanB Search is free software under the GNU GPL version 3 or later. Please read the license below.

[Files]
#include InputDir + "\runtime.iss"
Source: "{#Payload}\*"; DestDir: "{app}"; Excludes: "planb-search.dll,ffssw.dll,onnxruntime.dll,onnxruntime_providers_shared.dll"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\PlanB Search"; Filename: "{app}\bin\planb-search-app.exe"; WorkingDir: "{app}\bin"
Name: "{autodesktop}\PlanB Search"; Filename: "{app}\bin\planb-search-app.exe"; WorkingDir: "{app}\bin"

[Run]
Filename: "{app}\bin\planb-search-app.exe"; WorkingDir: "{app}\bin"; Description: "Launch PlanB Search"; Flags: postinstall nowait skipifsilent runasoriginaluser

[Code]
var
  InstalledSdk: String;

function SdkRoot(Param: String): String;
begin
  Result := InstalledSdk;
end;

function MatchesFile(const Path, Digest: String): Boolean;
begin
  Result := False;
  if FileExists(Path) then
    Result := CompareText(GetSHA256OfFile(Path), Digest) = 0;
end;

#include InputDir + "\verify.iss"

function UseSdk(const Folder: String): Boolean;
begin
  Result := False;
  if Folder = '' then Exit;
  if ValidSdk(Folder) then begin
    InstalledSdk := Folder;
    Log('Reusing verified SDK: ' + Folder);
    Result := True;
  end;
end;

procedure EnsureSdk;
var
  Parent, Target, Archive, Sidecar, Staging, Custom: String;
begin
  Parent := ExpandConstant('{autopf}\PlanB Search SDK');
  Target := Parent + '\{#ProductVersion}';
  Custom := ExpandConstant('{param:SDKDIR|}');
  if UseSdk(Custom) then Exit;
  if UseSdk(Target) then Exit;
  if not IsAdminInstallMode then
    if UseSdk(ExpandConstant('{commonpf64}\PlanB Search SDK\{#ProductVersion}')) then Exit;

  { Never overwrite a different build or an incomplete user directory. }
  if DirExists(Target) then
    RaiseException('The SDK folder contains a different or incomplete installation. Move it aside and retry: ' + Target);

  Sidecar := ExpandConstant('{src}\{#SdkName}');
  Archive := ExpandConstant('{tmp}\{#SdkName}');
  if FileExists(Sidecar) then begin
    if not CopyFile(Sidecar, Archive, False) then
      RaiseException('Cannot stage the SDK archive.');
  end else begin
    Log('Downloading matching SDK {#ProductVersion}');
    DownloadTemporaryFile(
      'https://github.com/LuganoPlanB/search-sdk/releases/download/v{#ProductVersion}/{#SdkName}',
      '{#SdkName}', '{#SdkHash}', nil);
  end;
  if not MatchesFile(Archive, '{#SdkHash}') then
    RaiseException('The SDK archive is not the expected build.');

  Staging := Parent + '\.install-' + IntToStr(Random(1000000000));
  if not ForceDirectories(Parent) then RaiseException('Cannot create ' + Parent);
  if not CreateDir(Staging) then RaiseException('Cannot create SDK staging folder.');
  try
    ExtractArchive(Archive, Staging, '', True, nil);
    if not ValidSdk(Staging) then RaiseException('Incomplete SDK extraction.');
    if not RenameFile(Staging, Target) then RaiseException('Cannot install SDK in ' + Target);
    InstalledSdk := Target;
    Log('Installed verified SDK: ' + Target);
  finally
    if DirExists(Staging) then DelTree(Staging, True, True, True);
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  try
    EnsureSdk;
  except
    Result := GetExceptionMessage + #13#10 +
      'Place the official {#SdkName} for v{#ProductVersion} beside Setup and retry.';
  end;
end;
