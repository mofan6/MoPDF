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
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#ReaderExe}"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\MoPDF"; Filename: "{app}\MoPDF.exe"
Name: "{autodesktop}\MoPDF"; Filename: "{app}\MoPDF.exe"; Tasks: desktopicon

[Registry]
; Offer Open With without taking over the user's default PDF handler.
Root: HKCU; Subkey: "Software\Classes\MoPDF.Document"; ValueType: string; ValueName: ""; ValueData: "MoPDF"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\MoPDF.Document\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\MoPDF.exe"",0"
Root: HKCU; Subkey: "Software\Classes\MoPDF.Document\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\MoPDF.exe"" ""%1"""
Root: HKCU; Subkey: "Software\Classes\.pdf\OpenWithProgids"; ValueType: none; ValueName: "MoPDF.Document"; Flags: uninsdeletevalue

[Run]
Filename: "{app}\MoPDF.exe"; Description: "{cm:LaunchProgram,MoPDF}"; Flags: nowait postinstall skipifsilent
