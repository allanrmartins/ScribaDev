[CmdletBinding()]
param(
    [string]$Qt = $env:QT_ROOT_DIR,
    [string]$Build,
    [string]$Stage = 'dist/cpp9/scribadev',
    [switch]$Cuda,
    [string]$CudaToolkit=$env:CUDA_PATH,
    [string]$CudaArchitectures='75-virtual;86-real;89-real',
    [switch]$BundleTurbo,
    [switch]$SkipBuild,
    [string]$Ftlc=$env:FTLC,
    [switch]$Installer,
    [string]$OutDir='installer/windows/out'
)
$ErrorActionPreference='Stop'
$environment=[Environment]::GetEnvironmentVariables()
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
if (!$Build) { $Build=if($Cuda){'build/cuda9'}else{'build/release9'} }
if (!$Qt) { $Qt="$PWD/build/qt/6.11.3/msvc2022_64" }
$Qt=(Resolve-Path -LiteralPath $Qt).Path
if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    $vswhere="${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $env:PATH="$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;$env:PATH"
}
function Test-ScribaExit([string]$Step) {
    if ($LASTEXITCODE -ne 0) { throw "$Step falhou ($LASTEXITCODE)" }
}
if (-not ('ScribaErrorMode' -as [type])) { Add-Type -TypeDefinition 'using System.Runtime.InteropServices;public static class ScribaErrorMode { [DllImport("kernel32.dll")]public static extern uint SetErrorMode(uint mode); }' -ErrorAction Stop }
$oldMode=[ScribaErrorMode]::SetErrorMode(0x8003)
$env:QT_FORCE_STDERR_LOGGING='1'
$env:QT_QPA_PLATFORM='offscreen'

if (!$SkipBuild -or $BundleTurbo) {
    cmake "-DSCRIBA_BUNDLE_TURBO=$($BundleTurbo.IsPresent)" -P tools/speech_model.cmake
    Test-ScribaExit 'Modelo'
}
if (!$SkipBuild) {
    cmake -P tools/speech_archives.cmake
    Test-ScribaExit 'Codecs de áudio'
    $options=@("-DSCRIBA_CUDA=$($Cuda.IsPresent)",'-DSCRIBA_DIARIZATION=ON')
    if($Cuda){
        if(!$CudaToolkit){$CudaToolkit='build/cuda135'}
        $toolkit=(Resolve-Path -LiteralPath $CudaToolkit).Path.Replace('\','/')
        if(!(Get-Command cl.exe -ErrorAction SilentlyContinue)){throw 'Use o Developer PowerShell x64 do Visual Studio para compilar com CUDA e Ninja.'}
        $options+=@('-G','Ninja','-DCMAKE_BUILD_TYPE=Release',"-DCUDAToolkit_ROOT=$toolkit","-DCMAKE_CUDA_COMPILER=$toolkit/bin/nvcc.exe","-DCMAKE_CUDA_ARCHITECTURES=$CudaArchitectures")
        $env:PATH="$toolkit/bin;$toolkit/bin/x64;$toolkit/nvvm/bin/x64;$env:PATH"
        if(!(Get-Command ninja.exe -ErrorAction SilentlyContinue)){
            $env:PATH="$env:VSINSTALLDIR\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;$env:PATH"
        }
    }
    cmake -S native -B $Build "-DCMAKE_PREFIX_PATH=$Qt" -DBUILD_TESTING=ON @options
    Test-ScribaExit 'Configuração'
    cmake --build $Build --config Release --parallel 6
    Test-ScribaExit 'Compilação'
    ctest --test-dir $Build -C Release -j 3 --output-on-failure --timeout 120
    Test-ScribaExit 'Testes'
}
$source=if(Test-Path "$Build/build.ninja"){$Build}else{"$Build/Release"}
$stagePath=[IO.Path]::GetFullPath($Stage,$PWD.Path)
if (Test-Path -LiteralPath $stagePath) { throw "Escolha um diretório -Stage novo para evitar misturar versões em $stagePath" }
New-Item -ItemType Directory -Path $stagePath | Out-Null
$names=@('ScribaDevApp.exe','scribadev.exe','scriba-wav.exe','scriba_desktop.dll','Qt6Core.dll','Qt6Network.dll',
    'Qt6Svg.dll','Qt6Widgets.dll','Qt6Gui.dll','whisper.LICENSE','assets','qt')
foreach($item in $names){Copy-Item -LiteralPath "$source/$item" -Destination $stagePath -Recurse}
# Only package the declared models, even after an incremental build.
New-Item -ItemType Directory -Path "$stagePath/models" | Out-Null
foreach($model in 'ggml-silero-v5.1.2.bin','silero.LICENSE','whisper-model-LICENSE.txt'){
    Copy-Item -LiteralPath "$source/models/$model" -Destination "$stagePath/models"
}
if($Cuda) {
    if(!(Test-Path "$source/cuda/ggml-cuda.dll")) { throw 'Plugin CUDA ausente.' }
    Copy-Item -LiteralPath "$source/cuda" -Destination $stagePath -Recurse
    if(!$CudaToolkit){$CudaToolkit='build/cuda135'}
    $terms=Get-Item "$CudaToolkit/LICENSE","$CudaToolkit/EULA.txt" -ErrorAction SilentlyContinue|Select-Object -First 1
    if(!$terms){throw 'Licença do CUDA indisponível.'}
    Copy-Item -LiteralPath $terms.FullName -Destination "$stagePath/cuda/NVIDIA-LICENSE.txt"
}
if(Test-Path "$source/models/diarization"){
    Copy-Item -LiteralPath "$source/models/diarization" -Destination "$stagePath/models" -Recurse
    foreach($lib in 'sherpa-onnx-c-api.dll','onnxruntime.dll','onnxruntime_providers_shared.dll'){
        Copy-Item -LiteralPath "$source/$lib" -Destination $stagePath
    }
}
if(Test-Path "$Build/archive-codecs/archive-audio.LICENSE"){
    Copy-Item -LiteralPath "$Build/archive-codecs/archive-audio.LICENSE" -Destination $stagePath
}
if($BundleTurbo){
    Copy-Item -LiteralPath 'build/speech/ggml-large-v3-turbo.bin' -Destination "$stagePath/models"
}
if($Ftlc) {
    $env:FTLC_CACHE_DIR="$PWD/build/ftlc-cache"
    & $Ftlc -o "$Build/check-ftlc.exe" native/check.cpp
    Test-ScribaExit 'FTLC'
    & "$Build/check-ftlc.exe"
    Test-ScribaExit 'Núcleo FTLC'
    & $Ftlc -o "$stagePath/scriba-wav.exe" native/wave_cli.cpp
    Test-ScribaExit 'Utilitário FTLC'
    & "$stagePath/scriba-wav.exe" inspect tests/fixtures/reuniao_exemplo/mic.wav
    Test-ScribaExit 'WAV FTLC'
}
foreach($rel in 'platforms/qwindows','platforms/qoffscreen','iconengines/qsvgicon','imageformats/qico','imageformats/qsvg','tls/qschannelbackend','styles/qmodernwindowsstyle') {
    $dir=Split-Path -Parent "$stagePath/$rel"
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    Copy-Item -LiteralPath "$source/$rel.dll" -Destination $dir
}
Copy-Item -LiteralPath 'LICENSE','THIRD-PARTY-LICENSES.md','native/vendor/toml.LICENSE' -Destination $stagePath
$vswhere="${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$crt=Get-ChildItem "$vs/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT" -Directory | Sort-Object FullName -Descending | Select-Object -First 1
if(!$crt){throw 'Bibliotecas redistribuíveis do MSVC ausentes.'}
Copy-Item "$($crt.FullName)/msvcp*.dll","$($crt.FullName)/vcruntime*.dll","$($crt.FullName)/concrt*.dll" -Destination $stagePath
if (Get-ChildItem -LiteralPath $stagePath -Recurse -File | Where-Object { $_.Name -match '(?i)python|pyside|shiboken|cython|pyinstaller|\.py[cdx]?$' }) { throw 'Dependência indevida no pacote' }
cmake "-Druntime=$stagePath" -P native/check_qt_runtime.cmake
Test-ScribaExit 'Dependências Qt do pacote'
$oldPath=$env:PATH
$oldLocal=$env:LOCALAPPDATA
$oldPlugins=$env:QT_PLUGIN_PATH
try {
    $env:PATH="$env:SystemRoot\System32;$env:SystemRoot"
    $env:QT_PLUGIN_PATH=$null
    $env:LOCALAPPDATA=("$PWD/build/package-test-"+[guid]::NewGuid().ToString("N"))
    & "$stagePath/scribadev.exe" --version
    Test-ScribaExit 'Versão'
    & "$stagePath/scribadev.exe" doctor --ui
    Test-ScribaExit 'Interface'
    $status=& "$stagePath/scribadev.exe" --check-runtime
    Test-ScribaExit 'Validação integrada'
    if(($status -join " ") -notmatch 'UI OK'){throw 'A validação terminou sem confirmar a interface.'}
    $status
    $diagnosis=& "$stagePath/scribadev.exe" doctor
    Test-ScribaExit 'Diagnóstico'
    if(($diagnosis -join " ") -notmatch 'Modelo: large-v3-turbo.*Dispositivo: .+Disponíveis: .+'){throw 'Diagnóstico de transcrição incompleto.'}
    $diagnosis
    $weights=@(Get-ChildItem "$stagePath/models" -File -Filter 'ggml-*.bin' | Where-Object Name -ne 'ggml-silero-v5.1.2.bin')
    if($BundleTurbo) {
        if($weights.Count -ne 1 -or $weights[0].Name -ne 'ggml-large-v3-turbo.bin'){throw 'Modelo inesperado no pacote offline'}
        & "$stagePath/scribadev.exe" components --model large-v3-turbo --check
        Test-ScribaExit 'Modelo offline'
    } elseif($weights.Count) {throw 'O pacote padrão não deve incluir pesos de transcrição'}
    $json=& "$stagePath/scribadev.exe" search --json
    Test-ScribaExit 'Busca'
    $json | ConvertFrom-Json | Out-Null
    if(Test-Path -LiteralPath "$source/check-providers.exe"){
        & "$source/check-providers.exe" "$stagePath/scribadev.exe" "$PWD/tests/fixtures/reuniao_exemplo"
        Test-ScribaExit 'Serviços locais de teste'
    }
} finally { $env:PATH=$oldPath; $env:LOCALAPPDATA=$oldLocal; $env:QT_PLUGIN_PATH=$oldPlugins }
if($Installer){
    $version=(& "$stagePath/scribadev.exe" --version) -replace '^scribadev v',''
    if($version -notmatch '^\d+\.\d+\.\d+(?:-native\.\d+)?$'){throw 'Versão nativa inválida'}
    $compiler=Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if(!$compiler){throw 'Inno Setup 6 ausente do PATH'}
    New-Item -ItemType Directory $OutDir -Force|Out-Null
    & $compiler.Source "/O$((Resolve-Path $OutDir).Path)" "/DAppVersion=$version" "/DDistDir=$stagePath" installer/windows/scribadev-native.iss
    Test-ScribaExit 'Inno Setup'
}
} finally {
    Pop-Location
    foreach($key in 'PATH','LOCALAPPDATA','QT_PLUGIN_PATH','QT_FORCE_STDERR_LOGGING','QT_QPA_PLATFORM','QT_SCALE_FACTOR','FTLC_CACHE_DIR'){
        [Environment]::SetEnvironmentVariable($key,$environment[$key],'Process')
    }
    if($null -ne $oldMode){[void][ScribaErrorMode]::SetErrorMode($oldMode)}
}
