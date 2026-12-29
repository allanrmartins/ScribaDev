#Requires -Version 7.2
[CmdletBinding()]
param([string]$OutDir='installer/windows/out',[string]$Qt=$env:QT_ROOT_DIR)
$ErrorActionPreference='Stop'
Set-Location (Join-Path $PSScriptRoot '../..')
if(!$Qt){cmake -P tools/qt-sdk.cmake; if($LASTEXITCODE){throw 'SDK Qt indisponível'}}
$stage="build/installer-$([Guid]::NewGuid().ToString('N'))/scribadev"
& ./tools/native-windows.ps1 -Qt $Qt -Stage $stage -Installer -OutDir $OutDir
