#Requires -Version 7.2
param(
    [string]$Package='dist/cpp9cuda/scribadev',
    [ValidateSet('cpu','cuda')][string[]]$Devices=@('cpu','cuda'),
    [ValidateRange(1,50)][int]$Trials=3,
    [string]$Output='build/turbo-times.csv'
)
$ErrorActionPreference='Stop'
Push-Location (Split-Path -Parent $PSScriptRoot)
$envBefore=[Environment]::GetEnvironmentVariables()
try {
    $exe=(Resolve-Path "$Package/scribadev.exe").Path
    foreach($item in 'Qt6Core.dll','Qt6Gui.dll','Qt6Widgets.dll','Qt6Network.dll','Qt6Svg.dll','platforms/qoffscreen.dll','scriba_desktop.dll'){
        if(!(Test-Path "$Package/$item")){throw "$item ausente"}
    }
    if(-not ('ScribaErrorMode' -as [type])){Add-Type -TypeDefinition 'using System.Runtime.InteropServices;public static class ScribaErrorMode { [DllImport("kernel32.dll")]public static extern uint SetErrorMode(uint mode); }'}
    $previous=[ScribaErrorMode]::SetErrorMode(0x8003)
    $base=("$pwd/build/bench-turbo-"+[Guid]::NewGuid().ToString('N')).Replace('\','/')
    New-Item -Type Directory "$base/ScribaDev" -Force|Out-Null
    $env:LOCALAPPDATA=$base
    $env:HOME=$base
    $env:QT_QPA_PLATFORM='offscreen'
    $env:QT_PLUGIN_PATH=$null
    $env:SCRIBA_WHISPER_MODEL=$null
    $env:PATH="$env:SystemRoot\System32;$env:SystemRoot"
    $weights='ggml-large-v3-turbo.bin'
    $model="$Package/models/$weights"
    if(!(Test-Path $model)){
        $model="build/speech/$weights"
        $env:SCRIBA_WHISPER_MODEL=(Resolve-Path $model).Path
    }
    if((Get-FileHash $model).Hash -ne '1fc70f774d38eb169993ac391eea357ef47c88757ef72ee5943879b7e8e2bc69'){throw 'Modelo inesperado'}
    $results=foreach($i in 0..$Trials){
        $order=$Devices.Clone()
        if($i%2){[array]::Reverse($order)}
        foreach($device in $order){
            $folder="$base/$device-$i/reunião"
            New-Item -ItemType Directory $folder -Force|Out-Null
            Copy-Item tests/fixtures/reuniao_exemplo/* -Destination $folder
            # Keep this comparison on Whisper even when the bundled default changes.
            @"
[whisper]
engine = "local"
model = "large-v3-turbo"
device = "$device"
[audio]
archive_format = "wav"
[summary]
enabled = false
[output]
recordings_dir = "$base/$device-$i"
export_dir = "$base/notes-$device-$i"
"@ | Set-Content -LiteralPath "$base/ScribaDev/config.toml" -Encoding utf8NoBOM
            $timer=[Diagnostics.Stopwatch]::StartNew()
            & $exe process $folder *> "$folder/bench.log"
            $timer.Stop()
            if($LASTEXITCODE){Get-Content "$folder/bench.log" -Tail 10|Out-Host; throw "$device falhou ($LASTEXITCODE)"}
            $meta=Get-Content "$folder/meta.json" -Raw|ConvertFrom-Json
            if($meta.whisper_device -ne $device -or $meta.whisper_fallback -or $meta.whisper_model -ne 'large-v3-turbo' -or !$meta.whisper_vad){throw "Dispositivo, modelo ou VAD incorreto em $folder/meta.json"}
            $turns=Get-Content "$folder/transcript.json" -Raw|ConvertFrom-Json
            if(!$turns -or !(Test-Path "$base/notes-$device-$i/reunião.md")){throw "Saída incompleta em $folder"}
            if($i){
                [pscustomobject]@{Device=$device;Trial=$i;Model=$meta.whisper_model;Seconds=[math]::Round($timer.Elapsed.TotalSeconds,4);AudioSeconds=$meta.duration_seconds;Text=$turns.text -join ' '}
            }
        }
    }
    $results|Export-Csv $Output
    $results|Format-Table
    "Resultados em $Output, perfil isolado $base"
} finally {
    foreach($key in 'PATH','HOME','LOCALAPPDATA','QT_PLUGIN_PATH','QT_QPA_PLATFORM','SCRIBA_WHISPER_MODEL'){
        [Environment]::SetEnvironmentVariable($key,$envBefore[$key],'Process')
    }
    if($null -ne $previous){[void][ScribaErrorMode]::SetErrorMode($previous)}
    Pop-Location
}
