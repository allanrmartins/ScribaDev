#Requires -Version 7.3
# Isolated profiles, same WAV and options, alternating launch order. No network.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Current,
    [Parameter(Mandatory)][string]$Package,
    [string]$Embedded,
    [string]$Previous,
    [ValidateRange(3,50)][int]$Trials=7,
    [switch]$Dual
)
$ErrorActionPreference='Stop'
$envBefore=[Environment]::GetEnvironmentVariables()
$executables=[ordered]@{}
foreach($key in 'Embedded','Previous','Current'){
    $path=Get-Variable -Name $key -ValueOnly
    if($path){$executables[$key]=(Resolve-Path -LiteralPath $path).Path}
}
$payload=(Resolve-Path -LiteralPath $Package).Path
$root=(New-Item -ItemType Directory "$PSScriptRoot/../build/bench-tiny-$([guid]::NewGuid())").FullName.Replace('\','/')
$fixture="$PSScriptRoot/../tests/fixtures/reuniao_exemplo"
try {
    if($IsWindows){
        if(!('ScribaErrorMode' -as [type])){Add-Type -TypeDefinition 'using System.Runtime.InteropServices;public static class ScribaErrorMode { [DllImport("kernel32.dll")]public static extern uint SetErrorMode(uint mode); }'}
        $priorMode=[ScribaErrorMode]::SetErrorMode(0x8003)
        foreach($cli in $executables.Values){
            cmake "-Druntime=$(Split-Path $cli)" -P "$PSScriptRoot/../native/check_qt_runtime.cmake"
            if($LASTEXITCODE){throw "Qt incompleto"}
        }
        $env:PATH="$env:SystemRoot/System32;$env:SystemRoot"
    } elseif(!$IsMacOS){throw 'Windows or macOS required'}
    $env:QT_PLUGIN_PATH=$null
    $env:SCRIBA_WHISPER_MODEL=$null
    $env:QT_QPA_PLATFORM='offscreen'
    foreach($key in $executables.Keys){
        $env:LOCALAPPDATA=$env:HOME="$root/$key"
        New-Item $env:HOME -ItemType Directory|Out-Null
        if($key -ne 'Embedded'){
            & $executables[$key] components --model tinyasr --from $payload *> "$root/$key/install.log"
            if($LASTEXITCODE){throw "Install failed for $key ($root)"}
        }
    }
    $cases=if($Dual){'dual'}else{'pt','auto','check'}
    $reference=@{}
    $rows=foreach($test in $cases){
        for($n=0;$n -le $Trials;$n++){
            $order=@($executables.Keys)
            if($n%2){[array]::Reverse($order)}
            # Rotate the middle entry as well for three-way comparisons.
            if($order.Count -eq 3){
                $i=$n%3
                $order=@($order[$i],$order[(1+$i)%3],$order[(2+$i)%3])
            }
            foreach($key in $order){
                if($test -eq 'check' -and $key -eq 'Embedded'){continue}
                $env:HOME=$env:LOCALAPPDATA="$root/$key"
                $profile=if($IsMacOS){"$env:HOME/Library/Application Support/ScribaDev"}else{"$env:HOME/ScribaDev"}
                $dir="$profile/recordings/$test-$n"
                New-Item $dir -ItemType Directory -Force|Out-Null
                Copy-Item -LiteralPath "$fixture/mic.wav","$fixture/meta.json" -Destination $dir
                if($Dual){Copy-Item -LiteralPath "$dir/mic.wav" -Destination "$dir/loopback.wav"}
                $lang=if($test -eq 'pt'){'pt'}else{'auto'}
                @"
[output]
recordings_dir='$profile/recordings'
export_dir='$profile/notes'
[whisper]
engine='local'
model='tinyasr'
language='$lang'
device='cpu'
[audio]
archive_format='wav'
keep_audio=true
[summary]
enabled=false
[diarization]
enabled=$($Dual.IsPresent.ToString().ToLowerInvariant())
only_on_ac=false
"@ | Set-Content "$profile/config.toml" -Encoding utf8NoBOM
                $arguments=if($test -eq 'check'){'components','--model','tinyasr','--check'}else{'transcribe',$dir,'--cpu'}
                $cli=$executables[$key]
                $clock=[Diagnostics.Stopwatch]::StartNew()
                & $cli @arguments *> "$dir/output.log"
                $clock.Stop()
                if($LASTEXITCODE){throw "Error in $dir/output.log"}
                if($test -ne 'check'){
                    $meta=Get-Content "$dir/meta.json" -Raw|ConvertFrom-Json
                    $words=(Get-Content "$dir/transcript.json" -Raw|ConvertFrom-Json).text -join ' '
                    if(!$words -or $meta.whisper_device -ne 'cpu' -or $meta.whisper_model -ne 'tinyasr' -or $meta.asr_languages.mic -ne 'pt'){throw "Invalid transcript $dir"}
                    if($Dual -and (!(Test-Path "$dir/voices.json") -or $meta.asr_languages.loopback -ne 'pt')){throw "Missing diarization or language in $dir"}
                    if(!$reference[$test]){$reference[$test]=$words}
                    if($reference[$test] -cne $words){throw "Transcript changed in $dir"}
                }
                if($n){[pscustomobject]@{Build=$key;Case=$test;Trial=$n;Ms=[math]::Round($clock.Elapsed.TotalMilliseconds,2)}}
            }
        }
    }
    $rows|Export-Csv "$root/times.csv"
    $rows|Group-Object Build,Case|ForEach-Object{
        $v=@($_.Group.Ms|Sort-Object)
        $median=($v[[math]::Floor(($v.Count-1)/2)]+$v[[math]::Floor($v.Count/2)])/2
        "$($_.Name) median $median ms ($v)"
    }
    "$root/times.csv"
} finally {
    foreach($k in 'PATH','HOME','LOCALAPPDATA','SCRIBA_WHISPER_MODEL','QT_PLUGIN_PATH','QT_QPA_PLATFORM'){
        [Environment]::SetEnvironmentVariable($k,$envBefore[$k],'Process')
    }
    if($null -ne $priorMode){[void][ScribaErrorMode]::SetErrorMode($priorMode)}
}
