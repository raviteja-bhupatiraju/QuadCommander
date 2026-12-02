; Inno Setup script for Quad Commander. Compiled by scripts\make-installer.ps1, which passes
;   /DAppVersion=x.y.z  /DSourceExe=<path to the statically linked quadcommander.exe>
; The native Visual C++ build is self-contained (wxWidgets and the C++ runtime are linked in), so it is the
; only program file shipped.
#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef SourceExe
  #define SourceExe "..\..\dist\win\quadcommander.exe"
#endif

[Setup]
; Fixed AppId: later versions upgrade this install in place instead of installing beside it.
AppId={{B7C5E0A2-4C1D-4E55-9F52-2D9A6E0B7A11}
AppName=Quad Commander
AppVersion={#AppVersion}
AppVerName=Quad Commander {#AppVersion}
AppPublisher=Ravi Teja Bhupatiraju
DefaultDirName={autopf}\Quad Commander
DefaultGroupName=Quad Commander
DisableProgramGroupPage=yes
OutputDir=..\..\dist\installer
OutputBaseFilename=QuadCommander-{#AppVersion}-setup
SetupIconFile=..\..\assets\quadcommander.ico
UninstallDisplayIcon={app}\quadcommander.exe
LicenseFile=..\..\LICENSE
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Per-user install by default (no admin prompt); the dialog lets users pick "for all users".
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
; Upgrades overwrite the previous install in place: same folder, same install scope, same chosen
; tasks, one uninstall entry. (Uninstalling first would also wipe nothing useful and risk settings.)
UsePreviousAppDir=yes
UsePreviousTasks=yes
UsePreviousPrivileges=yes
; A running copy is closed (and restarted) instead of failing on the locked exe.
CloseApplications=force
RestartApplications=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "explorermenu"; Description: "Add ""Open in Quad Commander"" to the folder context menu"; GroupDescription: "Explorer integration:"
Name: "portable"; Description: "Portable mode: keep settings in a data folder next to the program"; GroupDescription: "Settings:"; Flags: unchecked

[Files]
Source: "{#SourceExe}"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\..\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "portable.flag"; DestDir: "{app}"; Flags: ignoreversion; Tasks: portable

[Icons]
Name: "{group}\Quad Commander"; Filename: "{app}\quadcommander.exe"
Name: "{group}\Uninstall Quad Commander"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Quad Commander"; Filename: "{app}\quadcommander.exe"; Tasks: desktopicon

[Registry]
; Folder context menu (HKA = current user for per-user installs, all users for admin installs).
Root: HKA; Subkey: "Software\Classes\Directory\shell\QuadCommander"; ValueType: string; ValueData: "Open in Quad Commander"; Flags: uninsdeletekey; Tasks: explorermenu
Root: HKA; Subkey: "Software\Classes\Directory\shell\QuadCommander"; ValueName: "Icon"; ValueType: string; ValueData: "{app}\quadcommander.exe"; Tasks: explorermenu
Root: HKA; Subkey: "Software\Classes\Directory\shell\QuadCommander\command"; ValueType: string; ValueData: """{app}\quadcommander.exe"" ""%1"""; Tasks: explorermenu
Root: HKA; Subkey: "Software\Classes\Directory\Background\shell\QuadCommander"; ValueType: string; ValueData: "Open in Quad Commander"; Flags: uninsdeletekey; Tasks: explorermenu
Root: HKA; Subkey: "Software\Classes\Directory\Background\shell\QuadCommander"; ValueName: "Icon"; ValueType: string; ValueData: "{app}\quadcommander.exe"; Tasks: explorermenu
Root: HKA; Subkey: "Software\Classes\Directory\Background\shell\QuadCommander\command"; ValueType: string; ValueData: """{app}\quadcommander.exe"" ""%V"""; Tasks: explorermenu

[Run]
Filename: "{app}\quadcommander.exe"; Description: "{cm:LaunchProgram,Quad Commander}"; Flags: nowait postinstall skipifsilent

; Settings (per-user, or the data folder of a portable install) are never deleted by upgrade or uninstall.
