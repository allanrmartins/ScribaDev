param([string]$Destination='dist/native-source/ScribaDev')
$ErrorActionPreference='Stop'
Set-Location (Split-Path -Parent $PSScriptRoot)
if (Test-Path -LiteralPath $Destination){throw "Escolha uma pasta de destino nova para as fontes."}
$base=(New-Item -ItemType Directory $Destination).FullName
function Copy-ScribaInput([string]$Name) {
    $target=Join-Path $base $Name
    New-Item -ItemType Directory (Split-Path -Parent $target) -Force | Out-Null
    Copy-Item -LiteralPath $Name -Destination $target -Recurse
}
foreach($item in Get-ChildItem native -File){
    if($item.Extension -in '.hpp','.cpp','.c','.cmake','.in','.rc','.txt' -and $item.Name -ne 'runtime.cpp'){
        Copy-ScribaInput "native/$($item.Name)"
    }
}
foreach($path in @(
    'LICENSE','THIRD-PARTY-LICENSES.md','.gitattributes','.gitignore','native/vendor/toml.hpp','native/vendor/toml.LICENSE','native/vendor/silero.LICENSE',
    'scriba/assets','scriba/qt/icons','tests/fixtures/reuniao_exemplo',
    'tools/native-windows.ps1','tools/native-macos.sh','tools/qt-sdk.cmake','tools/speech_model.cmake',
    'tools/provider_check.cpp','tools/speech_check.cpp','tools/speech_detection_check.cpp','tools/native-flow.cmake',
    'tools/bench-turbo.ps1','tools/cuda-sdk.ps1','tools/speech_archives.cmake','tools/speech_archive_check.cpp',
    'tools/audit-ui.ps1','tools/bench-native.ps1','tools/source-native.ps1',
    'installer/windows/build-native.ps1','installer/windows/scribadev-native.iss','installer/macos/build-native.sh',
    'docs/validacao-v1.5.md','docs/bench-v1.5.csv','docs/comparacao-visual-v1.5.csv',
    'docs/desktop-nativo.md','docs/bench-tinyasr-native3.csv','docs/bench-whisper-tiny-vs-tinyasr.csv','docs/bench-whisper-tiny-vs-tinyasr-ram.csv',
    'docs/resultado-cpp9.md','docs/medidas-cpp9.csv','docs/codecs-cpp9.csv','docs/comparacao-visual-cpp9.csv',
    '.github/workflows/native.yml','.github/workflows/tinyasr.yml','tools/build-tinyasr.ps1','tools/tinyasr-flow.cmake','tools/tiny_session_check.cpp','tools/bench-tinyasr.ps1'
)){ Copy-ScribaInput $path }
Copy-ScribaInput 'README.md'
Copy-ScribaInput 'README.en.md'
if(Get-ChildItem $base -Recurse -File | Where-Object { $_.Extension -in '.py','.pyx','.pxi','.pyd','.pyc' }) { throw 'Arquivo legado no pacote de fontes' }
