; HEM-13-CLEANER Windows installer (Inno Setup 6)
; Installs the standalone app to Program Files with Start menu + desktop
; icons, and the VST3 plug-in to the system VST3 folder. Upgrades install
; over the old version; user settings in AppData are never touched.

#ifndef AppVersion
  #define AppVersion "0.2.2"
#endif
#define AppName "HEM-13-CLEANER (Claude)"
#define AppExe  "HEM13Cleaner.exe"

[Setup]
AppId={{FB0F6551-7D39-4A9D-BCE2-29731D5DDC78}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=The Hybrid Elite Mafia
DefaultDirName={autopf}\Hybrid Elite Mafia\HEM-13-CLEANER Claude
DefaultGroupName=Hybrid Elite Mafia
DisableProgramGroupPage=yes
OutputDir=..\dist
OutputBaseFilename=HEM-13-CLEANER-Claude-Setup-{#AppVersion}
Compression=lzma2
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
UninstallDisplayIcon={app}\{#AppExe}
CloseApplications=force
RestartApplications=no

[Tasks]
Name: "desktopicon"; Description: "Create a desktop icon"; GroupDescription: "Icons:"

[Files]
Source: "..\build\Release\{#AppExe}";        DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\Release\hem13_cli.exe";    DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\Release\assets\*";         DestDir: "{app}\assets"; Flags: ignoreversion recursesubdirs
Source: "..\build\Release\presets\*";        DestDir: "{app}\presets"; Flags: ignoreversion recursesubdirs
Source: "..\build\VST3\Release\HEM13Cleaner.vst3\*"; DestDir: "{commoncf64}\VST3\HEM13Cleaner.vst3"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#AppName}";           Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"
Name: "{group}\Uninstall {#AppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}";     Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#AppExe}"; Description: "Open {#AppName} now"; Flags: nowait postinstall skipifsilent
