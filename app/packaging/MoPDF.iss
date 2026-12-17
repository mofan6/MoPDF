[Setup]
AppId=MoPDF
AppName=MoPDF
AppVersion={#AppSemver}
AppPublisher=MoPDF
AppPublisherURL=https://github.com/mofan6/MoPDF
AppSupportURL=https://github.com/mofan6/MoPDF/issues
AppUpdatesURL=https://github.com/mofan6/MoPDF/releases/latest
VersionInfoVersion={#AppSemver}.0
VersionInfoProductName=MoPDF
DefaultDirName={localappdata}\Programs\MoPDF
PrivilegesRequired=lowest
DisableProgramGroupPage=yes
DisableDirPage=no
SetupIconFile=..\gfx\MoPDF.ico
UninstallDisplayIcon={app}\MoPDF.exe
UninstallFilesDir={app}\Uninstall
WizardStyle=modern dynamic
WizardBackColor=#FAF8FC
WizardBackColorDynamicDark=#2F2B37
Compression=lzma2
SolidCompression=yes
ChangesAssociations=yes
OutputBaseFilename={#PackageName}-install
#if TargetCPU == "x64"
SetupArchitecture=x64
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
#elif TargetCPU == "arm64"
; The 32-bit installer runs on Windows on Arm. The installed reader is native ARM64.
SetupArchitecture=x86
ArchitecturesAllowed=arm64
ArchitecturesInstallIn64BitMode=arm64
#else
SetupArchitecture=x86
ArchitecturesAllowed=x86compatible
#endif

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "zhcn"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"
Name: "zhtw"; MessagesFile: "compiler:Languages\ChineseTraditional.isl"

[Tasks]
Name: "documentformats"; Description: "{cm:AssociateDocuments}"; GroupDescription: "{cm:AssociationGroup}"
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#ReaderExe}"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\MoPDF"; Filename: "{app}\MoPDF.exe"
Name: "{autodesktop}\MoPDF"; Filename: "{app}\MoPDF.exe"; Tasks: desktopicon

[CustomMessages]
en.AssociationGroup=File associations (requests administrator approval)
zhcn.AssociationGroup=文件关联（会请求管理员权限）
zhtw.AssociationGroup=檔案關聯（會要求系統管理員權限）
en.AssociateDocuments=Associate PDF, XPS, OXPS, DjVu, DJV, CHM and EPUB
zhcn.AssociateDocuments=关联 PDF、XPS、OXPS、DjVu、DJV、CHM 和 EPUB
zhtw.AssociateDocuments=關聯 PDF、XPS、OXPS、DjVu、DJV、CHM 和 EPUB
en.DefaultApps=Confirm remaining file types in Windows Default Apps
zhcn.DefaultApps=在 Windows 默认应用中确认剩余格式
zhtw.DefaultApps=在 Windows 預設應用程式中確認其餘格式
en.RegistrationCancelled=Administrator approval was cancelled. MoPDF is installed. File associations were left unchanged.
zhcn.RegistrationCancelled=已取消管理员授权。MoPDF 已安装，文件关联未更改。
zhtw.RegistrationCancelled=已取消系統管理員授權。MoPDF 已安裝，檔案關聯未變更。
en.RegistrationError=Some file associations could not be registered. Open File associations in MoPDF to retry.
zhcn.RegistrationError=部分文件格式未能注册，请打开 MoPDF 主菜单中的“关联”重试。
zhtw.RegistrationError=部分檔案格式未能註冊，請開啟 MoPDF 主選單中的「關聯」重試。

[Run]
Filename: "{app}\MoPDF.exe"; Description: "{cm:LaunchProgram,MoPDF}"; Flags: nowait postinstall skipifsilent
Filename: "ms-settings:defaultapps?registeredAppUser=MoPDF"; Description: "{cm:DefaultApps}"; Flags: shellexec nowait postinstall skipifsilent unchecked; MinVersion: 10.0; Check: NeedsDefaultConfirmation

[UninstallRun]
Filename: "{app}\MoPDF.exe"; Parameters: "-unregister-formats"; Flags: runhidden waituntilterminated skipifdoesntexist; RunOnceId: "RemoveMoPDFFormats"

[Code]
var
  PendingDefaults: Boolean;

function NeedsDefaultConfirmation: Boolean;
begin
  Result := PendingDefaults;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Code: Integer;
begin
  if CurStep <> ssPostInstall then Exit;
  if not WizardIsTaskSelected('documentformats') then Exit;
  { Do not hang an unattended installation waiting for a UAC prompt. }
  if WizardSilent and not IsAdmin then
  begin
    Log('Skipped file associations in a non-elevated silent install.');
    Exit;
  end;
  if Exec(ExpandConstant('{app}\MoPDF.exe'), '-register-formats', '', SW_HIDE,
          ewWaitUntilTerminated, Code) then
  begin
    if Code = 0 then Exit;
    if Code = $4D01 then
    begin
      PendingDefaults := True;
      Exit;
    end;
    if Code = 1223 then
    begin
      Log('File association approval cancelled.');
      SuppressibleMsgBox(CustomMessage('RegistrationCancelled'), mbInformation, MB_OK, IDOK);
      Exit;
    end;
  end;
  Log('MoPDF registration failed with code ' + IntToStr(Code));
  SuppressibleMsgBox(CustomMessage('RegistrationError'), mbInformation, MB_OK, IDOK);
end;
