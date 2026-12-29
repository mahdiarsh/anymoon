; AnyMoon Remote Desktop - Standard Inno Setup Installer Script
; Produces a clean, widely-recognized Windows installer with:
;   - Install location picker (default: C:\Program Files\AnyMoon)
;   - Optional Desktop shortcut checkbox
;   - Native smooth progress bar
;   - Standalone unins000.exe + Programs and Features registration
;   - Full silent auto-update support (/VERYSILENT)

#define MyAppName "AnyMoon"
#ifndef MyAppVersion
#define MyAppVersion "2.0.46"
#endif
#define MyAppPublisher "Mahdiyar Shabpiray (AnyMoon)"
#define MyAppURL "https://github.com/mahdiyar-shabpiray/anymoon"
#define MyAppExeName "AnyMoon.exe"
#define BuildDir "..\.build-x64"

[Setup]
AppId={{8D6B4F3A-2E71-4C9B-9A4D-7F12E8C0A201}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} v{#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}/releases
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
AllowNoIcons=yes
PrivilegesRequired=admin
OutputDir={#BuildDir}
OutputBaseFilename=AnyMoon-Setup
SetupIconFile=..\Packaging\AnyMoon.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
UninstallDisplayName={#MyAppName}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
CloseApplications=force
RestartApplications=no
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
VersionInfoVersion={#MyAppVersion}.0
VersionInfoCompany={#MyAppPublisher}
VersionInfoDescription=AnyMoon Remote Desktop Setup
VersionInfoProductName={#MyAppName}
VersionInfoProductVersion={#MyAppVersion}.0
#ifdef UseSignTool
SignTool=anymoon_signtool
SignedUninstaller=yes
#endif

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: checkablealone

[Files]
Source: "{#BuildDir}\AnyMoon.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\Web\*"; DestDir: "{app}\Web"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; IconFilename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; IconFilename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Registry]
Root: HKLM; Subkey: "Software\AnyMoon"; ValueType: string; ValueName: "InstallLocation"; ValueData: "{app}"; Flags: uninsdeletekey
Root: HKLM; Subkey: "Software\AnyMoon"; ValueType: string; ValueName: "Version"; ValueData: "{#MyAppVersion}"; Flags: uninsdeletekey

[Run]
Filename: "netsh.exe"; Parameters: "advfirewall firewall delete rule name=""AnyMoon"""; Flags: runhidden
Filename: "netsh.exe"; Parameters: "advfirewall firewall add rule name=""AnyMoon"" dir=in action=allow program=""{app}\{#MyAppExeName}"" enable=yes profile=any"; Flags: runhidden
Filename: "{app}\{#MyAppExeName}"; Parameters: "--install-service"; Flags: runhidden
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
Filename: "{app}\{#MyAppExeName}"; Parameters: "--relaunch-panel"; Flags: nowait runhidden; Check: ShouldRelaunchPanel

[UninstallRun]
Filename: "netsh.exe"; Parameters: "advfirewall firewall delete rule name=""AnyMoon"""; Flags: runhidden; RunOnceId: "RemoveAnyMoonFirewall"

[UninstallDelete]
Type: filesandordirs; Name: "{app}\Web"
Type: filesandordirs; Name: "{app}"

[Code]
var
  ServiceWasRunning: Boolean;

function ShouldRelaunchPanel(): Boolean;
begin
  Result := WizardSilent and (Pos('--open-panel', GetCmdTail) > 0);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ResultCode: Integer;
  Tries: Integer;
begin
  Result := '';
  ServiceWasRunning := False;

  { Check if AnyMoon Windows service is currently running, and stop it cleanly }
  if Exec(ExpandConstant('{sys}\cmd.exe'), '/C sc query AnyMoon | findstr /I "RUNNING START_PENDING"', '', SW_HIDE, ewWaitUntilTerminated, ResultCode) and (ResultCode = 0) then
  begin
    ServiceWasRunning := True;
    Exec(ExpandConstant('{sys}\sc.exe'), 'stop AnyMoon', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
    for Tries := 1 to 25 do
    begin
      if Exec(ExpandConstant('{sys}\cmd.exe'), '/C sc query AnyMoon | findstr /I "STOPPED"', '', SW_HIDE, ewWaitUntilTerminated, ResultCode) and (ResultCode = 0) then
        Break;
      Sleep(200);
    end;
  end;

  { Close any running AnyMoon.exe instances (NEVER pass /T so we never kill this installer when launched by AnyMoon.exe) }
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/IM AnyMoon.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Sleep(250);
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM AnyMoon.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Sleep(250);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ResultCode: Integer;
begin
  if (CurStep = ssPostInstall) and ServiceWasRunning then
  begin
    Exec(ExpandConstant('{sys}\sc.exe'), 'start AnyMoon', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  end;
end;

function InitializeUninstall(): Boolean;
var
  ResultCode: Integer;
begin
  Result := True;
  { Stop and remove AnyMoon service if present }
  Exec(ExpandConstant('{sys}\sc.exe'), 'stop AnyMoon', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Sleep(400);
  Exec(ExpandConstant('{sys}\sc.exe'), 'delete AnyMoon', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  { Close running AnyMoon.exe processes (no /T) so the install directory can be deleted completely }
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/IM AnyMoon.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Sleep(300);
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM AnyMoon.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Sleep(300);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then
  begin
    RegDeleteValue(HKEY_CURRENT_USER, 'Software\Microsoft\Windows\CurrentVersion\Run', 'AnyMoon');
  end;
end;
