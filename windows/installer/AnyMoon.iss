; AnyMoon Remote Desktop - Standard Inno Setup Installer Script
; Produces a clean, widely-recognized Windows installer with:
;   - Install location picker (default: C:\Program Files\AnyMoon)
;   - Optional Desktop shortcut checkbox
;   - Native smooth progress bar
;   - Standalone unins000.exe + Programs and Features registration
;   - Full silent auto-update support (/VERYSILENT)

#define MyAppName "AnyMoon"
#define MyAppVersion "2.0.15"
#define MyAppPublisher "AnyMoon"
#define MyAppURL "https://github.com/mahdiarsh/anymoon"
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
Root: HKLM; Subkey: "Software\AnyMoon"; ValueType: string; ValueName: "InstallLocation"; ValueData: "{app}"
Root: HKLM; Subkey: "Software\AnyMoon"; ValueType: string; ValueName: "Version"; ValueData: "{#MyAppVersion}"

[Run]
Filename: "netsh.exe"; Parameters: "advfirewall firewall delete rule name=""AnyMoon"""; Flags: runhidden
Filename: "netsh.exe"; Parameters: "advfirewall firewall add rule name=""AnyMoon"" dir=in action=allow program=""{app}\{#MyAppExeName}"" enable=yes profile=any"; Flags: runhidden
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
Filename: "{app}\{#MyAppExeName}"; Flags: nowait; Check: WizardSilent

[UninstallRun]
Filename: "netsh.exe"; Parameters: "advfirewall firewall delete rule name=""AnyMoon"""; Flags: runhidden; RunOnceId: "RemoveAnyMoonFirewall"
