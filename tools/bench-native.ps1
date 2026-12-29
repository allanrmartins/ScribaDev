param([string]$Package="dist/cpp9/scribadev",[string]$Prior="dist/release6/scribadev")
$ErrorActionPreference="Stop"
$environment=[Environment]::GetEnvironmentVariables()
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
if (-not ('ScribaErrorMode' -as [type])) { Add-Type -TypeDefinition 'using System.Runtime.InteropServices;public static class ScribaErrorMode { [DllImport("kernel32.dll")]public static extern uint SetErrorMode(uint mode); }' -ErrorAction Stop }
$oldMode=[ScribaErrorMode]::SetErrorMode(0x8003)
$env:QT_FORCE_STDERR_LOGGING='1'
$env:QT_QPA_PLATFORM='offscreen'

$env:HF_HUB_OFFLINE='1'
$env:PIP_NO_INDEX='1'
$env:PYTHONPATH=$null
$env:PYTHONHOME=$null
$env:PYTHONUTF8='1'
$env:SCRIBA_WHISPER_MODEL=$null
$env:QT_PLUGIN_PATH=$null
$root="$pwd/build/bench-"+[Guid]::NewGuid().ToString("N")
$base=($root.Replace('\','/'))
$env:LOCALAPPDATA=$base
$env:HOME=$base
$env:PATH="$env:SystemRoot\System32;$env:SystemRoot"
$sets=[ordered]@{native=$Package}
if(Test-Path "$Prior/scribadev.exe"){$sets['hybrid']=$Prior}
foreach($dir in $sets.Values){
    if(!(Test-Path "$dir/scribadev.exe")){throw $dir}
    $all=Get-ChildItem $dir -Recurse -File -Force
    "$dir $($all.Count) arquivos $([math]::Round(($all | Measure-Object Length -Sum).Sum/1MB,2)) MiB"
}
New-Item -ItemType Directory "$base/ScribaDev/models" -Force|Out-Null
Copy-Item -LiteralPath 'build/speech/ggml-tiny.bin' -Destination "$base/ScribaDev/models/"
$results=foreach($action in 'version','search','ui','process'){
    $trials=if($action -eq 'process'){3}else{7}
    for($n=0;$n -le $trials;$n++){
        $order=@($sets.Keys)
        if($n%2){[array]::Reverse($order)}
        foreach($name in $order){
            $exe=(Resolve-Path "$($sets[$name])/scribadev.exe").Path
            [string[]]$params=switch($action){
                'version' {'--version'}
                'search' {'search';'--json';'--limit';'1'}
                'ui' {'doctor';'--ui'}
                'process' {
                    $recording="$base/$name-$n/gravações/reunião"
                    $model=if($name -eq 'hybrid'){(Resolve-Path build/model).Path.Replace('\','/')}else{'tiny'}
                    $config=@"
[whisper]
model = "$model"
device = "cpu"
[summary]
enabled = false
[diarization]
enabled = false
[audio]
archive_format = "wav"
[output]
export_dir = "$base/$name-$n/notes"
recordings_dir = "$base/$name-$n/gravações"
"@
                    Set-Content -LiteralPath "$base/ScribaDev/config.toml" -Value $config -Encoding utf8NoBOM
                    New-Item -ItemType Directory $recording -Force|Out-Null
                    Copy-Item tests/fixtures/reuniao_exemplo/* -Destination $recording
                    'process';$recording;'--cpu'
                }
            }
            $log="$base/$name-$action-$n.log"
            $watch=[Diagnostics.Stopwatch]::StartNew()
            & $exe @params *> $log
            $watch.Stop()
            if($LASTEXITCODE -ne 0){Get-Content $log -Tail 6 | Out-Host;throw "$action $name $LASTEXITCODE"}
            if($action -eq 'process'){
                if(!(Get-ChildItem "$base/$name-$n/notes/*.md") -or
                    !(Get-Content "$recording/transcript.json" -Raw|ConvertFrom-Json)){throw "Saída ausente"}
            }
            if($n){[pscustomobject]@{Build=$name;Action=$action;Trial=$n;Milliseconds=[math]::Round($watch.Elapsed.TotalMilliseconds,2)}}
        }
    }
}
$results | Export-Csv build/native-times.csv
$results | Group-Object Build,Action | ForEach-Object {
    $values=@($_.Group.Milliseconds | Sort-Object)
    "$($_.Name) $($values[$values.Count -shr 1]) ms ($values)"
}
"Perfis temporários em $root"
} finally {
    Pop-Location
    foreach($key in 'PATH','HOME','LOCALAPPDATA','QT_PLUGIN_PATH','QT_FORCE_STDERR_LOGGING','QT_QPA_PLATFORM','HF_HUB_OFFLINE','PIP_NO_INDEX','PYTHONPATH','PYTHONHOME','PYTHONUTF8','SCRIBA_WHISPER_MODEL'){
        [Environment]::SetEnvironmentVariable($key,$environment[$key],'Process')
    }
    [void][ScribaErrorMode]::SetErrorMode($oldMode)
}
