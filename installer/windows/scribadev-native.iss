; Instalador Windows do ScribaDev (#142 do épico #138).
;
; Decisões (épico #138):
; - Instalação POR USUÁRIO (PrivilegesRequired=lowest): sem UAC, casa com a
;   distribuição sem assinatura de código e com os dados em %LOCALAPPDATA%.
; - Qt, whisper.cpp e modelos locais incluídos.
; - O diretório do programa é separado. O aplicativo compartilha config/notas/índice (%LOCALAPPDATA%\ScribaDev
;   é preservado na desinstalação).
;
; Compilar: installer\windows\build-native.ps1 (C++ e ISCC).
; A versão vem por /DAppVersion=... (a partir do CMakeLists.txt).

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef DistDir
  #define DistDir "dist\scribadev"
#endif

[Setup]
AppId={{DDE23AB5-DD62-4D69-8976-9462CDB77283}}
AppName=ScribaDev Nativo
AppVersion={#AppVersion}
AppPublisher=Allan Martins
AppPublisherURL=https://github.com/allanrmartins/ScribaDev
AppSupportURL=https://github.com/allanrmartins/ScribaDev/issues
DefaultDirName={userpf}\ScribaDev Nativo
DefaultGroupName=ScribaDev Nativo
PrivilegesRequired=lowest
DisableProgramGroupPage=yes
OutputBaseFilename=ScribaDev-Nativo-{#AppVersion}-setup
SetupIconFile={#SourcePath}\..\..\scriba\assets\scriba.ico
UninstallDisplayIcon={app}\ScribaDevApp.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesInstallIn64BitMode=x64compatible

[Languages]
Name: "brazilianportuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"

[Tasks]
Name: "desktopicon"; Description: "Criar atalho na &Área de Trabalho"; GroupDescription: "Atalhos:"
Name: "autostart"; Description: "&Iniciar o ScribaDev junto com o Windows (bandeja)"; GroupDescription: "Inicialização:"; Flags: unchecked

[Files]
Source: "{#DistDir}\*"; DestDir: "{app}"; Excludes: "\.scriba-package.json,\LICENSE,\THIRD-PARTY-LICENSES.md"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#SourcePath}\..\..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourcePath}\..\..\THIRD-PARTY-LICENSES.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\ScribaDev Nativo"; Filename: "{app}\ScribaDevApp.exe"
Name: "{userdesktop}\ScribaDev Nativo"; Filename: "{app}\ScribaDevApp.exe"; Tasks: desktopicon
; autostart minimizado (só bandeja), como o autostart do app faz
Name: "{userstartup}\ScribaDev Nativo"; Filename: "{app}\ScribaDevApp.exe"; Parameters: "--minimized"; Tasks: autostart

[Run]
Filename: "{app}\ScribaDevApp.exe"; Description: "Abrir o ScribaDev agora"; Flags: nowait postinstall skipifsilent

[UninstallRun]
; nada: dados do usuário (%LOCALAPPDATA%\ScribaDev) são preservados de propósito
