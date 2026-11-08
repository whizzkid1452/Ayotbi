#ifndef StageFolder
    #error StageFolder is required
#endif
#ifndef OutputFolder
    #error OutputFolder is required
#endif
#ifndef AyotbiVersion
    #error AyotbiVersion is required
#endif

[Setup]
AppId={{FB9BAA58-A020-43F5-955C-3566FDEFF62A}
AppName=Ayotbi
AppVersion={#AyotbiVersion}
AppPublisher=Ayotbi
DefaultDirName={localappdata}\Programs\Ayotbi
DefaultGroupName=Ayotbi
UninstallDisplayIcon={app}\Ayotbi.exe
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
CloseApplications=yes
RestartApplications=no
Compression=lzma2
SolidCompression=yes
OutputDir={#OutputFolder}
OutputBaseFilename=Ayotbi-{#AyotbiVersion}-windows-x64

[Files]
Source: "{#StageFolder}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\Ayotbi"; Filename: "{app}\Ayotbi.exe"
