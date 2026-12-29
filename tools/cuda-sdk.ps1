#Requires -Version 7.2
# NVIDIA redistributable archives, extracted locally without installing drivers.
[CmdletBinding()]
param()
$ErrorActionPreference='Stop'
$root=Join-Path $PSScriptRoot '../build/cuda135'
New-Item -ItemType Directory -Force $root|Out-Null
$base='https://developer.download.nvidia.com/compute/cuda/redist'
function Get-ScribaArchive([string]$Name,[string]$Remote,[string]$Digest) {
    $target=Join-Path $root $Name
    if(!$Digest -or $Digest -notmatch '^[0-9a-f]{64}$'){throw "Invalid manifest entry for $Name"}
    if(!(Test-Path -LiteralPath $target)){
        curl.exe -fsSL --retry 3 "$base/$Remote" -o "$target.part"
        if($LASTEXITCODE -or (Get-FileHash -LiteralPath "$target.part").Hash -ne $Digest){throw "Failed to verify $Name"}
        Move-Item -LiteralPath "$target.part" -Destination $target
    }elseif((Get-FileHash -LiteralPath $target).Hash -ne $Digest){throw "Invalid cached file $target"}
    return $target
}
$manifest=Get-ScribaArchive 'redistrib.json' 'redistrib_13.5.1.json' '81f1329f2a63653bbc90ca8c4bdbb818490faa2f44073e48085fb72fe8bff443'
$packages=Get-Content -Raw -LiteralPath $manifest | ConvertFrom-Json
foreach($name in 'cuda_nvcc','cuda_cudart','cccl','cuda_crt','libnvvm','libcublas'){
    $item=$packages.$name.'windows-x86_64'
    $archive=Get-ScribaArchive "$name.zip" $item.relative_path $item.sha256
    tar.exe -xf $archive -C $root --strip-components=1
    if($LASTEXITCODE){throw "Could not extract $archive"}
}
Write-Host "CUDA 13.5.1 disponível em $root"
