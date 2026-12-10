; gibAudio offline installer (Inno Setup 6). Built by scripts\package.ps1, which passes
; AppVersion, NumVersion and Stage (the folder holding the files to ship).
;
; Installs the app wherever the user picks (default Program Files\gibAudio), with
; optional Start menu / desktop shortcuts and "start with Windows". The audio effect
; itself (the APO) is installed later by the app's setup wizard on the devices the user
; chooses; uninstalling removes it from every device and puts back what it replaced.

#ifndef AppVersion
  #define AppVersion "0.0.0-dev"
#endif
#ifndef NumVersion
  #define NumVersion "0.0.0.0"
#endif
#ifndef Stage
  #define Stage "..\dist\stage"
#endif

[Setup]
AppId={{6C1E2A57-3B8D-4F0A-9E61-5A2D7C4B9F13}
AppName=gibAudio
AppVersion={#AppVersion}
AppVerName=gibAudio {#AppVersion}
AppPublisher=gibAudio
AppPublisherURL=https://github.com/EIegance/gibAudio
AppSupportURL=https://github.com/EIegance/gibAudio/issues
AppUpdatesURL=https://github.com/EIegance/gibAudio/releases
VersionInfoVersion={#NumVersion}
VersionInfoProductTextVersion={#AppVersion}
DefaultDirName={autopf}\gibAudio
DisableProgramGroupPage=yes
DisableWelcomePage=no
; Program Files and the audio engine both need administrator rights
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputBaseFilename=gibAudio-{#AppVersion}-Setup
SetupIconFile=..\src\ui\res\gibaudio.ico
WizardSmallImageFile=wizard-small.png
UninstallDisplayIcon={app}\gibAudio.exe
UninstallDisplayName=gibAudio
WizardStyle=modern
Compression=lzma2/ultra64
SolidCompression=yes
CloseApplications=yes
RestartApplications=no
AppMutex=Local\gibAudio.SingleInstance,Local\GibAudio.SingleInstance

[Tasks]
Name: "startmenu"; Description: "Add gibAudio to the &Start menu"
Name: "desktopicon"; Description: "Create a &desktop shortcut"; Flags: unchecked
Name: "startup"; Description: "Start gibAudio with &Windows (in the tray, for quick access)"; Flags: unchecked

[Files]
Source: "{#Stage}\gibAudio.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Stage}\gibAudioApoSetup.exe"; DestDir: "{app}"; Flags: ignoreversion
; The APO ships in apo\: gibAudioApoSetup copies it to Program Files\gibAudio\gibAudioApo.dll,
; the copy Windows' audio engine loads (and keeps locked), so this one is always replaceable.
Source: "{#Stage}\apo\gibAudioApo.dll"; DestDir: "{app}\apo"; Flags: ignoreversion
Source: "{#Stage}\presets\*"; DestDir: "{app}\presets"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#Stage}\LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Stage}\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Stage}\THIRD_PARTY_NOTICES.md"; DestDir: "{app}"; Flags: ignoreversion

[InstallDelete]
; factory presets are replaced wholesale on upgrade (user presets live in %APPDATA%)
Type: filesandordirs; Name: "{app}\presets"

[Icons]
Name: "{autoprograms}\gibAudio"; Filename: "{app}\gibAudio.exe"; Tasks: startmenu
Name: "{autodesktop}\gibAudio"; Filename: "{app}\gibAudio.exe"; Tasks: desktopicon

[Run]
; Upgrade: if the audio effect is already installed, swap in the new DLL (audio pauses ~1 s).
Filename: "{app}\gibAudioApoSetup.exe"; Parameters: "update"; Flags: runhidden waituntilterminated; \
  StatusMsg: "Updating the gibAudio audio effect..."; Check: ApoInstalled
; "Start with Windows": the same per-user Run value the app's Settings toggle uses.
Filename: "{sys}\reg.exe"; \
  Parameters: "add ""HKCU\Software\Microsoft\Windows\CurrentVersion\Run"" /v gibAudio /t REG_SZ /d ""\""{app}\gibAudio.exe\"" --autostart"" /f"; \
  Flags: runhidden runasoriginaluser waituntilterminated; Tasks: startup
Filename: "{app}\gibAudio.exe"; Description: "Open gibAudio and set up my mic"; \
  Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallRun]
; Remove the effect from every device (restoring Equalizer APO etc. where it was moved aside).
Filename: "{app}\gibAudioApoSetup.exe"; Parameters: "uninstall --all"; Flags: runhidden waituntilterminated; RunOnceId: "RemoveApo"
Filename: "{sys}\reg.exe"; Parameters: "delete ""HKCU\Software\Microsoft\Windows\CurrentVersion\Run"" /v gibAudio /f"; \
  Flags: runhidden waituntilterminated; RunOnceId: "RemoveStartup"

[Code]
function ApoInstalled: Boolean;
begin
  Result := FileExists(ExpandConstant('{commonpf64}\gibAudio\gibAudioApo.dll'));
end;
