param(
    [string]$Package='build/cpu9',
    [string]$Reference='build/visual',
    [string]$Output='build/pure-visual',
    [switch]$Reuse,
    [switch]$LegacyProfile,
    [string]$Dialogs
)
$ErrorActionPreference='Stop'
$environment=[Environment]::GetEnvironmentVariables()
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
if (-not ('ScribaErrorMode' -as [type])) { Add-Type -TypeDefinition 'using System.Runtime.InteropServices;public static class ScribaErrorMode { [DllImport("kernel32.dll")]public static extern uint SetErrorMode(uint mode); }' -ErrorAction Stop }
$oldMode=[ScribaErrorMode]::SetErrorMode(0x8003)
if(!$Reuse -and $IsWindows) {
    foreach($file in 'Qt6Core.dll','Qt6Gui.dll','Qt6Network.dll','Qt6Widgets.dll','Qt6Svg.dll',
                     'platforms/qoffscreen.dll','iconengines/qsvgicon.dll','scriba_desktop.dll') {
        if(!(Test-Path -LiteralPath "$Package/$file" -PathType Leaf)){throw "Pacote de teste incompleto. Falta $Package/$file"}
    }
}
$env:QT_FORCE_STDERR_LOGGING='1'
$env:QT_QPA_PLATFORM='offscreen'
# The historical captures use this temporary profile name for the path fields.
$env:SCRIBA_VERIFY_PROFILE_NAME='tmpst9u4mqb'
$extraArgs=@(if($LegacyProfile){'--legacy-profile'})

Add-Type -AssemblyName System.Drawing
if (-not ('ScribaPixels' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class ScribaPixels {
    public static int Different(IntPtr a, IntPtr b, int n) {
        var left=new int[n];var right=new int[n];
        Marshal.Copy(a,left,0,n);Marshal.Copy(b,right,0,n);
        int result=0;
        for(int i=0;i<n;++i)if(left[i]!=right[i])result++;
        return result;
    }
}
'@
}
function Compare-ScribaFrame([string]$expected,[string]$actual){
    $a=[Drawing.Bitmap]::new($expected)
    $b=[Drawing.Bitmap]::new($actual)
    try {
        if($a.Width -ne $b.Width -or $a.Height -ne $b.Height){return -1}
        $box=[Drawing.Rectangle]::new(0,0,$a.Width,$a.Height)
        $aBits=$a.LockBits($box,'ReadOnly','Format32bppArgb')
        $bBits=$b.LockBits($box,'ReadOnly','Format32bppArgb')
        try {return [ScribaPixels]::Different($aBits.Scan0,$bBits.Scan0,$a.Width*$a.Height)}
        finally {$a.UnlockBits($aBits);$b.UnlockBits($bBits)}
    } finally {$a.Dispose();$b.Dispose()}
}
$results=foreach($scale in '1','1.5'){
    $env:QT_SCALE_FACTOR=$scale
    $prev=if($scale -eq '1'){$Reference}else{"$Reference/scale-$scale"}
    foreach($theme in 'claude','sublime','vscode','light'){
        $dest=[IO.Path]::GetFullPath("$Output/$scale/$theme",$PWD.Path)
        if(!$Reuse){
            & "$Package/scribadev.exe" --verify-ui $dest $theme @extraArgs 2>&1 | Out-Null
            if($LASTEXITCODE){throw "Falha ao renderizar $theme $scale"}
        }
        $files=@(Get-ChildItem "$prev/reference/$theme" -Filter '*.png')
        if(!$files){throw 'Referência visual ausente'}
        if($Dialogs){
            $extra=@(Get-ChildItem "$Dialogs/$scale/reference/$theme" -Filter '*.png')
            if(!$extra){throw 'Referência de diálogos ausente'}
            $files+=$extra
        }
        foreach($original in $files){
            $file="$dest/$($original.Name)"
            $difference=if(Test-Path -LiteralPath $file){Compare-ScribaFrame $original.FullName $file}else{-2}
            [pscustomobject]@{Scale=$scale;Theme=$theme;Screen=$original.BaseName;DifferentPixels=$difference}
        }
    }
}
$results | Export-Csv "$Output/result.csv"
$results | Group-Object Screen | ForEach-Object {
    [pscustomobject]@{Screen=$_.Name;Exact=@($_.Group|Where-Object DifferentPixels -eq 0).Count;Example=$_.Group[0].DifferentPixels}
} | Format-Table
} finally {
    Pop-Location
    foreach($key in 'PATH','LOCALAPPDATA','QT_PLUGIN_PATH','QT_FORCE_STDERR_LOGGING','QT_QPA_PLATFORM','QT_SCALE_FACTOR','FTLC_CACHE_DIR','SCRIBA_VERIFY_PROFILE_NAME'){
        [Environment]::SetEnvironmentVariable($key,$environment[$key],'Process')
    }
    if($null -ne $oldMode){[void][ScribaErrorMode]::SetErrorMode($oldMode)}
}
