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
Source: "{#LegacyList}"; DestDir: "{tmp}"; DestName: "legacy-1.1.sha256"; Flags: deleteafterinstall; AfterInstall: ReadLegacyInventory
Source: "{#DistPath}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
[Icons]
Name: "{group}\CBA03 Studio"; Filename: "{app}\CBA03Studio.exe"; Check: not IsPortable
[Run]
Filename: "{app}\CBA03Studio.exe"; Description: "Launch CBA03 Studio"; Flags: nowait postinstall skipifsilent
[Code]
var
  LegacyRuntime: Boolean;
  RetiredFiles: TArrayOfString;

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
  LegacyRuntime := False;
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
    Result := 'This directory contains another CBA03 Studio channel. Select a different directory.'
  else if FileExists(Dir + 'CBA03Studio.exe') and FileExists(Dir + 'runtime\.studio-owned') and
          LoadStringFromFile(Dir + 'runtime\studio-runtime.txt', Marker) then
    LegacyRuntime := Trim(String(Marker)) = '07a5c222e4667398';
end;

procedure ReadLegacyInventory;
var
  Inventory: String;
begin
  Inventory := ExpandConstant(CurrentFileName);
  if LegacyRuntime and (CompareText(GetSHA256OfFile(Inventory), '{#GetSHA256OfFile(LegacyList)}') = 0) then
    LoadStringsFromFile(Inventory, RetiredFiles);
end;

function HasLocalPath(const Root, FileName: String): Boolean;
var
  Path: String;
  Item: TFindRec;
begin
  Result := False;
  Path := FileName;
  repeat
    if not FindFirst(Path, Item) then Exit;
    FindClose(Item);
    if (Item.Attributes and FILE_ATTRIBUTE_REPARSE_POINT) <> 0 then Exit;
    if CompareText(Path, Root) = 0 then
    begin
      Result := True;
      Exit;
    end;
    Path := ExtractFileDir(Path);
  until Length(Path) < Length(Root);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Root, Name, OldMetadata: String;
  I: Integer;
begin
  if (CurStep <> ssPostInstall) or (GetArrayLength(RetiredFiles) = 0) then Exit;
  { Remove only unchanged files identified in the verified 1.1.x release inventory. }
  Root := ExpandConstant('{app}');
  for I := 0 to GetArrayLength(RetiredFiles) - 1 do
  begin
    Name := AddBackslash(Root) + Copy(RetiredFiles[I], 67, MaxInt);
    try
      if HasLocalPath(Root, Name) and
         (CompareText(GetSHA256OfFile(Name), Copy(RetiredFiles[I], 1, 64)) = 0) then
        DeleteFile(Name);
    except
      Log('Could not verify obsolete file, keeping ' + Name);
    end;
  end;
  { Even an empty .dist-info directory can mask the new version in importlib.metadata.
    RemoveDir only succeeds on empty directories. }
  OldMetadata := AddBackslash(Root) + 'runtime\Lib\site-packages\robotmc-0.2.2.dist-info';
  if HasLocalPath(Root, OldMetadata) and not FileExists(OldMetadata + '\METADATA') then
  begin
    if HasLocalPath(Root, OldMetadata + '\licenses') then
      RemoveDir(OldMetadata + '\licenses');
    RemoveDir(OldMetadata);
  end;
end;
