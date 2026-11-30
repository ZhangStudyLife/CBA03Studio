#ifdef GsUsb
#define ReleaseName "CBA03Studio-gsusb"
#define InstallId "{{A5633A2C-0466-4928-8B29-0AD7892CD983}"
#define DisplayName "CBA03 Studio (gs_usb)"
#else
#define ReleaseName "CBA03Studio"
#define InstallId "{{1B8EABF3-9C49-47D3-93F2-BF7579C61795}"
#define DisplayName "CBA03 Studio"
#endif

[Setup]
AppId={#InstallId}
AppName={#DisplayName}
AppVersion={#StudioVersion}
AppPublisher=ZhangStudyLife
AppPublisherURL=https://github.com/ZhangStudyLife
AppSupportURL=https://github.com/ZhangStudyLife/CBA03Studio
DefaultDirName={localappdata}\Programs\{#ReleaseName}
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DefaultGroupName={#DisplayName}
DisableProgramGroupPage=yes
WizardStyle=modern
Compression=lzma2/fast
SolidCompression=yes
OutputDir={#OutputPath}
OutputBaseFilename={#ReleaseName}-v{#StudioVersion}-windows-x64
SetupIconFile=..\assets\studio.ico
UninstallDisplayIcon={app}\CBA03Studio.exe
VersionInfoVersion={#StudioVersion}.0
VersionInfoProductVersion={#StudioVersion}
VersionInfoProductTextVersion={#StudioVersion}
VersionInfoProductName=CBA03 Studio
AppMutex=CBA03Studio.Gui
SetupMutex=CBA03Studio.Setup
CloseApplications=no
RestartApplications=no
Uninstallable=not IsPortable
CreateUninstallRegKey=not IsPortable
[Files]
Source: "{#DistPath}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
[Icons]
Name: "{group}\CBA03 Studio"; Filename: "{app}\CBA03Studio.exe"; Check: not IsPortable
[Run]
Filename: "{app}\CBA03Studio.exe"; Description: "Launch CBA03 Studio"; Flags: nowait postinstall skipifsilent
[Code]
function IsPortable: Boolean;
begin
  Result := ExpandConstant('{param:PORTABLE|0}') = '1';
end;
