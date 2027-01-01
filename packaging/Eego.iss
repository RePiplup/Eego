#ifndef Payload
  #error Define Payload as the extracted Eego release directory
#endif
#ifndef ReleaseVersion
  #error Define ReleaseVersion as the desktop release version
#endif

[Setup]
AppId=RePiplup.Eego
AppName=Eego
AppVersion={#ReleaseVersion}
VersionInfoVersion={#ReleaseVersion}.0
DefaultDirName={localappdata}\Programs\Eego
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DisableProgramGroupPage=yes
DisableDirPage=auto
OutputBaseFilename=Eego-{#ReleaseVersion}-windows-x64-setup
SetupIconFile=..\apps\Eego\assets\eego.ico
UninstallDisplayIcon={app}\HandmadeBTQuick.exe
Compression=lzma2/fast
WizardStyle=modern
RestartApplications=no

[Files]
Source: "{#Payload}\*"; DestDir: "{app}"; Excludes: "secure-dns-hosts.txt"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#Payload}\core\secure-dns-hosts.txt"; DestDir: "{app}\core"; Flags: onlyifdoesntexist uninsneveruninstall
Source: "Enable-EdgeAssistant.ps1"; DestDir: "{app}\browser"; Flags: ignoreversion

#define EdgeHost "Software\Microsoft\Edge\NativeMessagingHosts\org.handmadebt.bridge"
#define ChromeHost "Software\Google\Chrome\NativeMessagingHosts\org.handmadebt.bridge"

[Registry]
Root: HKCU; Subkey: "{#EdgeHost}"; ValueType: string; ValueData: "{app}\browser\native-host.json"
Root: HKCU; Subkey: "{#ChromeHost}"; ValueType: string; ValueData: "{app}\browser\native-host.json"

[Icons]
Name: "{userprograms}\Eego\Eego"; Filename: "{app}\HandmadeBTQuick.exe"; WorkingDir: "{app}"
Name: "{userprograms}\Eego\启用 Edge 下载助手"; Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -STA -WindowStyle Hidden -ExecutionPolicy Bypass -File ""{app}\browser\Enable-EdgeAssistant.ps1"""
Name: "{userprograms}\Eego\Browser Setup"; Filename: "{app}\Browser-Setup.cmd"; WorkingDir: "{app}"

[Run]
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; Parameters: "-NoProfile -STA -WindowStyle Hidden -ExecutionPolicy Bypass -File ""{app}\browser\Enable-EdgeAssistant.ps1"""; Description: "在 Microsoft Edge 中启用 Eego 下载助手"; Flags: postinstall nowait skipifsilent; Check: not IsEegoUpdate
Filename: "{app}\HandmadeBTQuick.exe"; WorkingDir: "{app}"; Flags: nowait; Check: IsEegoUpdate

[Code]
// Retire only exact, unmodified archives from the previous installer.
procedure RetireSource(Name, Digest: String);
var
  FileName: String;
begin
  FileName := ExpandConstant('{app}\sources\') + Name;
  if FileExists(FileName) then
    try
      if CompareText(GetSHA256OfFile(FileName), Digest) = 0 then
        DeleteFile(FileName);
    except
      Log('Leaving unreadable archive in place: ' + Name);
    end;
end;

procedure CurStepChanged(Step: TSetupStep);
begin
  if Step = ssPostInstall then
  begin
    RetireSource('HandmadeBT-source.zip', 'cf051b872c6ef9eb1085c796d607798f2fc1481ab0df22cfe42a514241caa25d');
    RetireSource('qtbase-everywhere-src-6.8.3.tar.xz', '56001b905601bb9023d399f3ba780d7fa940f3e4861e496a7c490331f49e0b80');
    RetireSource('qtdeclarative-everywhere-src-6.8.3.tar.xz', '1f03a2b8f5588b4face7da87926e9b2c1372b3a32157c52df07a75067a9db1af');
    RetireSource('qtsvg-everywhere-src-6.8.3.tar.xz', '35eb516460f00f264eb504baa253432384351cf23fb9980a5857190e8deef438');
  end;
end;

procedure RemoveBrowserHostIfOwned(Key: String);
var
  Manifest: String;
begin
  if RegQueryStringValue(HKCU, Key, '', Manifest) and
     (CompareText(Manifest, ExpandConstant('{app}\browser\native-host.json')) = 0) then
  begin
    RegDeleteValue(HKCU, Key, '');
    RegDeleteKeyIfEmpty(HKCU, Key);
  end;
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
begin
  if Step = usUninstall then
  begin
    RemoveBrowserHostIfOwned('{#EdgeHost}');
    RemoveBrowserHostIfOwned('{#ChromeHost}');
  end;
end;

function IsEegoUpdate: Boolean;
begin
  Result := ExpandConstant('{param:EEGOUPDATE|0}') = '1';
end;
