; Windows installer (Inno Setup 6). CI passes the version and the staged package folder:
;   ISCC.exe /DAppVersion=1.8.0 /DSourceDir=C:\path\to\dist /OC:\path\to\artifacts packaging\simpleavshow.iss
#ifndef AppVersion
  #error Pass /DAppVersion=x.y.z
#endif
#ifndef SourceDir
  #error Pass /DSourceDir=<staged package folder>
#endif
; Held by the running app (src/app/main.cpp).
#define RunningMutex "SimpleAVShowRunning"

[Setup]
; Never change AppId: updates and the uninstaller find the existing installation by it.
AppId={{49FCD5AD-F1C0-485F-8FDD-A2D64B2B7DB0}
AppName=SimpleAVShow
AppVersion={#AppVersion}
AppVerName=SimpleAVShow {#AppVersion}
AppPublisher=SimpleAVShow contributors
AppPublisherURL=https://github.com/SimpleAVL/simpleAVshow
AppSupportURL=https://github.com/SimpleAVL/simpleAVshow/issues
AppUpdatesURL=https://github.com/SimpleAVL/simpleAVshow/releases
VersionInfoVersion={#AppVersion}
OutputBaseFilename=SimpleAVShow-windows-x86_64-setup
SetupIconFile=..\assets\icon.ico
UninstallDisplayIcon={app}\bin\simpleavshow.exe
UninstallDisplayName=SimpleAVShow
WizardStyle=modern
Compression=lzma2/max
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Qt 6.8 needs Windows 10 1809.
MinVersion=10.0.17763
; Always installs for the current user, without an administrator prompt.
PrivilegesRequired=lowest
DefaultDirName={autopf}\SimpleAVShow
DisableProgramGroupPage=yes
ChangesAssociations=yes
; Setup must never close a running show, so it asks and waits (see also PrepareToInstall). "--mcp-proxy" helpers
; end with the app that started them, so nothing else needs closing.
AppMutex={#RunningMutex}
CloseApplications=no
; An update first deletes the old libraries, which a cancelled installation could not bring back.
AllowCancelDuringInstall=no

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[InstallDelete]
; Libraries renamed or dropped by the new version must not stay behind. Only libraries, and only in a folder this
; installer set up: anything else in there may belong to the user.
Type: files; Name: "{app}\bin\*.dll"; Check: UpdatesExistingCopy
Type: filesandordirs; Name: "{app}\plugins"; Check: UpdatesExistingCopy

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{autoprograms}\SimpleAVShow"; Filename: "{app}\bin\simpleavshow.exe"
Name: "{autodesktop}\SimpleAVShow"; Filename: "{app}\bin\simpleavshow.exe"; Tasks: desktopicon

[Registry]
Root: HKA; Subkey: "Software\Classes\.savshow"; ValueType: string; ValueData: "SimpleAVShow.Show"; Flags: uninsdeletevalue uninsdeletekeyifempty
Root: HKA; Subkey: "Software\Classes\SimpleAVShow.Show"; ValueType: string; ValueData: "SimpleAVShow show"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\SimpleAVShow.Show\DefaultIcon"; ValueType: string; ValueData: "{app}\bin\simpleavshow.exe,0"
Root: HKA; Subkey: "Software\Classes\SimpleAVShow.Show\shell\open\command"; ValueType: string; ValueData: """{app}\bin\simpleavshow.exe"" ""%1"""
Root: HKA; Subkey: "Software\Classes\.savpack"; ValueType: string; ValueData: "SimpleAVShow.Package"; Flags: uninsdeletevalue uninsdeletekeyifempty
Root: HKA; Subkey: "Software\Classes\SimpleAVShow.Package"; ValueType: string; ValueData: "SimpleAVShow show package"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\SimpleAVShow.Package\DefaultIcon"; ValueType: string; ValueData: "{app}\bin\simpleavshow.exe,0"
Root: HKA; Subkey: "Software\Classes\SimpleAVShow.Package\shell\open\command"; ValueType: string; ValueData: """{app}\bin\simpleavshow.exe"" ""%1"""

[Run]
Filename: "{app}\bin\simpleavshow.exe"; Description: "{cm:LaunchProgram,SimpleAVShow}"; Flags: nowait postinstall skipifsilent
; The app's own updater runs Setup with /SILENT /RELAUNCH=1.
Filename: "{app}\bin\simpleavshow.exe"; Flags: nowait runasoriginaluser; Check: Relaunch

[UninstallDelete]
; The rebuildable audio cache can take many gigabytes. Settings and autosaves stay.
Type: filesandordirs; Name: "{localappdata}\SimpleAVShow\SimpleAVShow\cache\audio-pcm-v1-le"

[Code]
function UpdatesExistingCopy: Boolean;
begin
  Result := FileExists(ExpandConstant('{app}\unins000.exe')) and FileExists(ExpandConstant('{app}\bin\simpleavshow.exe'));
end;

function Relaunch: Boolean;
begin
  Result := WizardSilent and (ExpandConstant('{param:RELAUNCH|0}') = '1');
end;

{ AppMutex is only checked when Setup starts; the app may have been opened while the wizard was waiting. }
function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if CheckForMutexes('{#RunningMutex}') then
    Result := 'SimpleAVShow is running. Close it, then start the installation again.';
end;
