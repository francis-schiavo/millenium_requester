; Inno Setup 6 script for the Windows installer (per-user, unsigned):
;   <OutputDir>\millenium-requester-<ver>-windows-x64-setup.exe
;
; Build after build-zip.ps1, from the folder it leaves in <build>\package:
;   iscc /DAppVersion=0.1.0 /DSourceDir=build\release\package\millenium-requester-0.1.0-windows-x64 ^
;        /DOutputDir=dist packaging\windows\installer.iss
; Silent install for tests: setup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /DIR=<folder>

#ifndef AppVersion
  #error Pass /DAppVersion=<x.y.z>
#endif
#ifndef SourceDir
  #error Pass /DSourceDir=<folder made by build-zip.ps1>
#endif
#ifndef OutputDir
  #define OutputDir "."
#endif

[Setup]
AppId={{472A7FDE-07EC-462F-9E61-BC3CE3E3D96D}
AppName=Millenium Requester
AppVersion={#AppVersion}
AppVerName=Millenium Requester {#AppVersion}
AppPublisher=The Millenium Requester contributors
AppPublisherURL=https://github.com/francis-schiavo/millenium_requester
DefaultDirName={autopf}\Millenium Requester
DefaultGroupName=Millenium Requester
DisableProgramGroupPage=yes
; Per-user install: no administrator rights, {autopf} is %LOCALAPPDATA%\Programs.
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
LicenseFile={#SourceDir}\LICENSE.txt
OutputDir={#OutputDir}
OutputBaseFilename=millenium-requester-{#AppVersion}-windows-x64-setup
Compression=lzma2
SolidCompression=yes
UninstallDisplayIcon={app}\millenium_requester.exe
; Relative to this script's folder.
SetupIconFile=..\icons\millenium-requester.ico
UninstallDisplayName=Millenium Requester

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\Millenium Requester"; Filename: "{app}\millenium_requester.exe"
Name: "{autoprograms}\Uninstall Millenium Requester"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Millenium Requester"; Filename: "{app}\millenium_requester.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\millenium_requester.exe"; Description: "{cm:LaunchProgram,Millenium Requester}"; Flags: nowait postinstall skipifsilent
