#if VER != EncodeVer(6,7,4)
  #error Both channels require Inno Setup 6.7.4 to match the bundled license and source.
#endif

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
Compression=lzma2/max
SolidCompression=yes
OutputDir={#OutputPath}
OutputBaseFilename={#ReleaseName}-v{#StudioVersion}-windows-x64
SetupIconFile=..\assets\studio.ico
UninstallDisplayIcon={app}\CBA03Studio.exe
VersionInfoVersion={#StudioVersion}.0
VersionInfoProductVersion={#StudioVersion}
VersionInfoProductTextVersion={#StudioVersion}
VersionInfoProductName=CBA03 Studio
VersionInfoDescription={#DisplayName} Setup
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

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Dir, Existing: String;
  Marker: AnsiString;
begin
  Result := '';
  Dir := AddBackslash(ExpandConstant('{app}'));
  if FileExists(Dir + 'studio-channel.txt') then
  begin
    if not LoadStringFromFile(Dir + 'studio-channel.txt', Marker) then
    begin
      Result := 'Cannot read the CBA03 Studio channel in the selected directory.';
      Exit;
    end;
    Existing := Trim(String(Marker));
  end
  else if FileExists(Dir + 'CBA03Studio.exe') then
  begin
    { Older packages had no marker. Only the factory edition shipped this DLL. }
    if FileExists(Dir + 'libdm_device.dll') then
      Existing := 'CBA03Studio'
    else
      Existing := 'CBA03Studio-gsusb';
  end
  else
    Exit;
  if Existing <> '{#ReleaseName}' then
    Result := 'This directory contains another CBA03 Studio channel. Select a different directory.';
end;
