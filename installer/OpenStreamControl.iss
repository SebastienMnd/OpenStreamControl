; OpenStreamControl — Inno Setup 6 Windows Installer Script
; Produces: OpenStreamControl-Setup-<Version>.exe

#ifndef AppVersion
  #define AppVersion "0.4.0"
#endif

#define AppName "OpenStreamControl"
#define AppPublisher "Sebastien M."
#define AppURL "https://github.com/SebastienMnd/OpenStreamControl"
#define AppExeName "OpenStreamControl.exe"

[Setup]
AppId={{8D7E4A62-5C31-4B9E-A82C-1F200E054300}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppURL}
AppSupportURL={#AppURL}/issues
AppUpdatesURL={#AppURL}/releases
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
AllowNoIcons=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputDir=..\dist
OutputBaseFilename=OpenStreamControl-Setup-{#AppVersion}
SetupIconFile=..\apps\desktop\resources\app.ico
UninstallDisplayIcon={app}\{#AppExeName}
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
AppMutex=Local\OpenStreamControl_SingleInstance
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "french"; MessagesFile: "compiler:Languages\French.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "autostart"; Description: "Lancer OpenStreamControl au démarrage de Windows (réduit dans le System Tray)"; GroupDescription: "Démarrage automatique :"; Flags: checkedonce

[Files]
Source: "..\build\OpenStreamControl.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\ui\index.html"; DestDir: "{app}\ui"; Flags: ignoreversion
Source: "..\build\plugins\*"; DestDir: "{app}\plugins"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\build\store\*"; DestDir: "{app}\store"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#AppName}"; Filename: "{app}\{#AppExeName}"
Name: "{group}\{cm:UninstallProgram,{#AppName}}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExeName}"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "OpenStreamControl"; ValueData: """{app}\{#AppExeName}"" --minimized"; Flags: uninsdeletevalue; Tasks: autostart

[Run]
Filename: "{app}\{#AppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(AppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
