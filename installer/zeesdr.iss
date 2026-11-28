; SPDX-License-Identifier: GPL-3.0-or-later
; ZeeSDR installer (Inno Setup 6). Built by scripts/package.ps1, which passes the defines below:
;   ISCC /DAppVersion=0.2.0 /DAppFileVersion=0.2.0.0 /DAppSourceDir=<out\ZeeSDR-0.2.0-win-x64> /DOutputDir=<out> [/DSourceInfo=<SOURCE.txt>] zeesdr.iss
; Per-machine (Program Files, needs admin): the WinUSB driver helper (zeesdr-driver-helper.exe) runs elevated, so it
; must live in a folder only administrators can write to (Phase 1d plan, R10). Unsigned for now (design spec, section 3).

#ifndef AppVersion
  #define AppVersion "0.2.0"
#endif
#ifndef AppFileVersion
  #define AppFileVersion "0.2.0.0"
#endif
#ifndef AppSourceDir
  #define AppSourceDir "..\out\ZeeSDR-" + AppVersion + "-win-x64"
#endif
#ifndef OutputDir
  #define OutputDir "..\out"
#endif
; The page shown before installing: package.ps1 passes the version-specific SOURCE.txt (/DSourceInfo=<stage>\SOURCE.txt, the GPL source
; offer); a bare ISCC run shows the generic text.
#ifndef SourceInfo
  #define SourceInfo "before-install.txt"
#endif

[Setup]
; Never change AppId: Windows uses it to find the installed copy for upgrades and uninstall.
AppId={{719EFEF5-97E1-43CD-A883-DD6B23DE9D0A}
AppName=ZeeSDR
AppVersion={#AppVersion}
AppVerName=ZeeSDR {#AppVersion}
AppPublisher=ZeeSDR contributors
AppCopyright=Copyright (C) ZeeSDR contributors. GNU GPL v3 or later.
VersionInfoVersion={#AppFileVersion}
VersionInfoProductVersion={#AppFileVersion}
VersionInfoDescription=ZeeSDR Setup
DefaultDirName={autopf}\ZeeSDR
DefaultGroupName=ZeeSDR
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Windows 10 1809, the app's TargetPlatformMinVersion.
MinVersion=10.0.17763
OutputDir={#OutputDir}
OutputBaseFilename=ZeeSDR-{#AppVersion}-win-x64-setup
SetupIconFile=..\assets\brand\zeesdr.ico
UninstallDisplayIcon={app}\ZeeSDR.exe
UninstallDisplayName=ZeeSDR {#AppVersion}
WizardStyle=modern
; GPLv3 section 6: tell the person installing where the source is (a bare path is relative to this script).
InfoBeforeFile={#SourceInfo}
Compression=lzma2
SolidCompression=yes
; Restart Manager closes a running ZeeSDR before files are replaced.
CloseApplications=yes
RestartApplications=no
ChangesAssociations=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[InstallDelete]
; The engine loads every DLL in modules\: drop an older version's modules so a removed one is never loaded.
Type: filesandordirs; Name: "{app}\modules"

[Files]
; The GPL source (GPLv3 section 6(a)): ZeeSDR-<ver>-source.zip, ZeeSDR-<ver>-third-party-source.zip and README-SOURCE.txt go to {app}\source.
; package.ps1 fails the build unless this line, the Start-menu entry below and the files in the stage folder are all there.
Source: "{#AppSourceDir}\source\*"; DestDir: "{app}\source"; Flags: ignoreversion
Source: "{#AppSourceDir}\*"; DestDir: "{app}"; Excludes: "source\*"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\ZeeSDR"; Filename: "{app}\ZeeSDR.exe"; WorkingDir: "{app}"; Comment: "Software-defined radio receiver"
Name: "{autodesktop}\ZeeSDR"; Filename: "{app}\ZeeSDR.exe"; WorkingDir: "{app}"; Tasks: desktopicon
Name: "{autoprograms}\ZeeSDR source code"; Filename: "{app}\source"; Comment: "The complete corresponding source code (GPLv3)"

[Run]
; runasoriginaluser: the app starts as the signed-in user, not with the installer's admin rights.
Filename: "{app}\ZeeSDR.exe"; Description: "{cm:LaunchProgram,ZeeSDR}"; Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallDelete]
; Only the program folder. Settings (%APPDATA%\ZeeSDR) and logs (%LOCALAPPDATA%\ZeeSDR) stay, so a reinstall keeps
; them; docs/INSTALL.md says how to remove them by hand.
Type: dirifempty; Name: "{app}"
