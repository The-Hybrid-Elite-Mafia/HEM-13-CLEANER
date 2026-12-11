; HEM-13-CLEANER (GPT version) Windows installer (Inno Setup 6)
; Installs beside the Claude version: own AppId, folder and icons.
; Also installs the "HEM-13-CLEANER GPT" VST3 plug-in into the Windows VST3 folder.

#ifndef AppVersion
  #define AppVersion "0.1.2"
#endif
#define AppName "HEM-13-CLEANER (GPT)"
#define AppExe  "hem13_cleaner.exe"

[Setup]
AppId={{68DC75BE-E6AE-4FE2-9B53-859829D30651}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=The Hybrid Elite Mafia
DefaultDirName={autopf}\Hybrid Elite Mafia\HEM-13-CLEANER GPT
DefaultGroupName=Hybrid Elite Mafia
DisableProgramGroupPage=yes
OutputDir=..\dist
OutputBaseFilename=HEM-13-CLEANER-GPT-Setup-{#AppVersion}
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
Source: "..\build\Release\{#AppExe}";             DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\Release\hem13_cli.exe";         DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\Release\assets\faceplate.png";  DestDir: "{app}\assets"; Flags: ignoreversion
Source: "..\build\Release\assets\control_atlas.png"; DestDir: "{app}\assets"; Flags: ignoreversion
Source: "..\build\VST3\Release\HEM13Cleaner-GPT.vst3\*"; DestDir: "{commoncf64}\VST3\HEM13Cleaner-GPT.vst3"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#AppName}";           Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"
Name: "{group}\Uninstall {#AppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}";     Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#AppExe}"; Description: "Open {#AppName} now"; WorkingDir: "{app}"; Flags: nowait postinstall skipifsilent
