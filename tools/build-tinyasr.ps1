#Requires -Version 7.3
using namespace System.IO
using namespace System.IO.Compression

[CmdletBinding()]
param(
    # Optional offline copy of the same upstream revision, never modified.
    [string]$Source,
    [ValidateSet('thin','fat')][string]$Lto = 'thin',
    [string]$Output = 'build/tinyasr-dist'
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
if (!$IsWindows -and !$IsMacOS) { throw 'Use Windows x64 ou macOS.' }
$revision = 'c2e03f26442ab2e4b9e14c3919a85eede2f86d84'
$inputs = [ordered]@{
    'Cargo.toml' = '5dab821465c3c5bdbdbc9ec7b6738b77385054771b2f769d0b907feeba013507'
    'LICENSE' = 'cfc7749b96f63bd31c3c42b5c471bf756814053e847c10f3eb003417bc523d30'
    'README.md' = '3f25bd3997641798fca095e2aa9762ab4ac62f6555e11c3f0c601681f7942a6b'
    'include/tinyasr.h' = '56637eb7785bbe79e38f97dc445ff47773f4f24ae1aa18bf379d1aec177962d5'
    'include/tinylid.h' = 'ec9f63396528f6cdd334b81620dc48c1bb9c0f6d0d1329cf3667b066a64d719b'
    'models/en-es-it-pt.tzf.gz' = '7f2dcfcf16abd076769291aff538afa48ae08697c1ec69b90c7b9896f28b2e20'
    'models/silero_vad.onnx.gz' = '4f4fd094f7d05a852d037c5c190c91fd2c0b87047f4f788da63ad7322e7fbc13'
    'models/tinylid.bin.gz' = '3c5a84e8ef21c8245f07a9fe1f3ea2c0bf1366b2a2db7ecc26668d491ecf8e79'
    'src/compat.rs' = '614383a0ce7af31c866327faba418dab9911cd3c3124088af0a0e08b625fc3f0'
    'src/context.rs' = '0532367a667e7239d198368f196b5be100102c4835544988f201de58a89ab531'
    'src/fbank.rs' = '890d44a9b95c8713578043099470f6eb9c85f06bf65629a12eaba48e6a86b1f0'
    'src/ffi.rs' = '353a6fa6b764f3860819cd976e811615df386f329b087ba0197a2d97574912ed'
    'src/file.rs' = '5eda0b1b404576e085e2c12d82214f4dd0b97373c0f0c1d6054ef760a1ecc4ad'
    'src/kernels.rs' = '4d47ec9d2dccd5a5d1a97a9d86f155604392ae9f19b8d9da357fb84e36f6e08b'
    'src/lib.rs' = 'ca2a8fb8882f19071f30cc39184c22e3e5949ce3cd04a2841529a6a7dfaeab08'
    'src/lid/ffi.rs' = '868efbf536ffe2bff50483eb9671a2dc0aaf35f7629926f7d1f97ab9db9b897a'
    'src/lid/gemm.rs' = '96caced11bfc060be46114b151ea1289dd1b60891a49ff1754cfcb9ff3d8ccfa'
    'src/lid/mod.rs' = 'be8a8d08ce817d1617fa7d07f7d119a3efdf839cd8177856f458269746d00934'
    'src/model.rs' = 'ad99b47f7e30680a27dff64a12d36dddd22c01a65fab979826830461de5bac96'
    'src/no_std_runtime.rs' = '33009222938f7172063f71c39ee6827112b08f41ca6ffc5d94676c7a70f597e7'
    'src/onnx.rs' = '0317d82b2f81170f25415414efe17d28d341ffe9150f78d665255a1a03ee0245'
    'src/par.rs' = '3549556d97823388fa3270cc1620687265a1fd7fafe4bd8b07ff99a20d21c05c'
    'src/pool.rs' = '9d4519d57b8d08dfcca6f54c05cb25c200ad59b3e8a228733bffa9c4e9926e24'
    'src/session.rs' = '1a5e2778bfc1f4bb550ed55d8299c759e45f5fadb90a6ef24c5b940d302b3285'
    'src/text.rs' = '2e4042106043cf88d0353242b1ae67ea4922e1cbea4c97b443ce86d08013f3d2'
    'src/tinypar.rs' = '0ecdbedf6b90130b2c075ea3daa425decc0f2a87e8d0f306e78a644c487ea694'
    'src/vad.rs' = 'edc328e0feb44cade8e3d4678bd666413e79c427328815f5d825bde184d2a819'
    'src/zapformer.rs' = '45c60a80cbef8e01ff36adfeca3df5edd9d924c8a241f7d2cc0a51a2526ca984'
}
$models = [ordered]@{
    'en-es-it-pt.tzf' = '93d31b5893148bc52012611ad0075fd84d1b51eee5b32bac8fca39fa1c8afdf3'
    'silero_vad.onnx' = 'f6f4407b41e05e277e7f5cfd9b9ae957b1dfe763c6076a934734c0b448e09b31'
    'tinylid.bin' = 'fd4535843d26625a3267b5ca269e145007c62188da718672930bb409653e64bc'
}

function Assert-FileHash([string]$Path, [string]$Digest) {
    if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $Digest) {
        throw "SHA-256 inválido em $Path"
    }
}

# Qt qUncompress expects a four-byte big-endian size, then a zlib stream.
function New-QtArchive([string]$Path, [string]$Destination) {
    $file = [File]::OpenRead($Path)
    try {
        $out = [File]::Create($Destination)
        try {
            $out.Write([BitConverter]::GetBytes([Net.IPAddress]::HostToNetworkOrder([int]$file.Length)))
            $z = [ZLibStream]::new($out, [CompressionLevel]::Optimal)
            try { $file.CopyTo($z) } finally { $z.Dispose() }
        } finally { $out.Dispose() }
    } finally { $file.Dispose() }
}

$Output = [Path]::GetFullPath($Output, $PWD.Path)
if (Test-Path -LiteralPath $Output) { throw "Escolha um destino novo para -Output. Já existe $Output" }
$work = [Directory]::CreateDirectory("$Output/work").FullName
$src = [Directory]::CreateDirectory("$work/src-tree").FullName
foreach ($file in $inputs.Keys) {
    if (!$IsWindows -and $file.StartsWith('models/')) { continue }
    $dest = "$src/$file"
    [void][Directory]::CreateDirectory([Path]::GetDirectoryName($dest))
    if ($Source) {
        Copy-Item -LiteralPath "$Source/$file" -Destination $dest
    } else {
        $url = "https://raw.githubusercontent.com/dkaraush/tinyasr/$revision/$file"
        Invoke-WebRequest -Uri $url -OutFile $dest -MaximumRetryCount 3 -RetryIntervalSec 3
    }
    Assert-FileHash $dest $inputs[$file]
}

Push-Location $src
try {
    cargo generate-lockfile --offline
    $targets = if ($IsWindows) { 'x86_64-pc-windows-msvc' } else { 'x86_64-apple-darwin', 'aarch64-apple-darwin' }
    foreach ($target in $targets) {
        # Keep runtime SIMD dispatch on x86 and NEON on arm64. Never tune to the build runner.
        cargo --config "profile.release.lto=`"$Lto`"" rustc --offline --locked --release --features c-api --lib --crate-type cdylib --target $target --target-dir "$work/target"
    }
} finally { Pop-Location }

if ($IsWindows) {
    $platform = [Directory]::CreateDirectory("$Output/windows").FullName
    $plugin = "$platform/tinyasr.dll"
    Copy-Item -LiteralPath "$work/target/x86_64-pc-windows-msvc/release/tinyasr.dll" -Destination $plugin
} else {
    $platform = [Directory]::CreateDirectory("$Output/macos").FullName
    $plugin = "$platform/libtinyasr.dylib"
    $slices = foreach ($target in $targets) { "$work/target/$target/release/libtinyasr.dylib" }
    lipo -create @slices -output $plugin
    # -verify_arch consumes all remaining arguments as architecture names.
    lipo $plugin -verify_arch arm64 x86_64
    codesign --force --sign - $plugin
    codesign --verify --strict $plugin
}

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class ScribaTinyTest {
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate uint Version();
    public static void Verify(string path, string[] symbols) {
        var handle = NativeLibrary.Load(path);
        try {
            foreach (var name in symbols) NativeLibrary.GetExport(handle, name);
            var version = Marshal.GetDelegateForFunctionPointer<Version>(NativeLibrary.GetExport(handle, "tinyasr_version"))();
            if (version != 10) throw new Exception("TinyASR ABI " + version);
        } finally { NativeLibrary.Free(handle); }
    }
}
'@
[ScribaTinyTest]::Verify($plugin, @(
    'tinyasr_load', 'tinyasr_load_file', 'tinyasr_free', 'tinyasr_set_threads',
    'tinyasr_file_new', 'tinyasr_file_set_context', 'tinyasr_file_push', 'tinyasr_file_finish',
    'tinyasr_file_next', 'tinyasr_file_free', 'tinyasr_session_new', 'tinyasr_session_set_context',
    'tinyasr_session_push', 'tinyasr_session_free', 'tinylid_detect', 'tinylid_free',
    'tinylid_load', 'tinylid_set_threads', 'tinylid_set_vad'
))
"API 10 OK · $plugin"
$files = @($plugin)
if ($IsWindows) {
    $data = [Directory]::CreateDirectory("$Output/models").FullName
    foreach ($name in $models.Keys) {
        $raw = "$work/$name"
        $inputFile = [File]::OpenRead("$src/models/$name.gz")
        try {
            $gz = [GZipStream]::new($inputFile, [CompressionMode]::Decompress)
            try {
                $expanded = [File]::Create($raw)
                try { $gz.CopyTo($expanded) } finally { $expanded.Dispose() }
            } finally { $gz.Dispose() }
        } finally { $inputFile.Dispose() }
        Assert-FileHash $raw $models[$name]
        New-QtArchive $raw "$data/$name.qz"
    }
    Copy-Item -LiteralPath "$src/LICENSE", "$PSScriptRoot/../native/vendor/silero.LICENSE" -Destination $data
    $files += (Get-ChildItem -LiteralPath $data -File).FullName
}
foreach ($item in $files) {
    $hash = (Get-FileHash -LiteralPath $item -Algorithm SHA256).Hash.ToLowerInvariant()
    "$hash  $([Path]::GetFileName($item))"
}
