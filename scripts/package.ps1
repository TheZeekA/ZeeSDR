# SPDX-License-Identifier: GPL-3.0-or-later
# Builds a ZeeSDR release: Release build (native + app), a self-contained `dotnet publish` (the .NET runtime, the
# Windows App SDK runtime and the VC++ runtime all ship app-local), a portable zip and, when Inno Setup 6 is
# installed, the installer. The published app must pass its own --self-test before anything is zipped.
#   scripts/package.ps1 [-Version 0.1.0] [-NoBuild] [-NoNative] [-NoSelfTest] [-NoInstaller] [-Adapter warp]
# Output (repo out/):
#   out/ZeeSDR-<ver>-win-x64/                 the published app folder (what the zip and the installer contain)
#   out/ZeeSDR-<ver>-win-x64-portable.zip
#   out/ZeeSDR-<ver>-win-x64-setup.exe        only when ISCC.exe is found
[CmdletBinding()]
param(
    # SemVer: 1.2.3 or 1.2.3-rc.1. The file version (Major.Minor.Patch.0) drops the pre-release label.
    [string]$Version = '0.1.0',
    # Skip scripts/build-app.ps1 (use the existing build/all-x64-release and app build).
    [switch]$NoBuild,
    # Build only the app, not the native superbuild (CI builds that itself, with its own vcpkg setup).
    [switch]$NoNative,
    [switch]$NoSelfTest,
    [switch]$NoInstaller,
    # The renderer adapter for the self-test: "default" on a real PC, "warp" on a GPU-less CI runner.
    [string]$Adapter = $(if ($env:ZSR_TEST_ADAPTER) { $env:ZSR_TEST_ADAPTER } else { 'default' }),
    [int]$SelfTestSeconds = 150,
    # Parallel jobs for the native build; ZEESDR_JOBS overrides it. dotnet publish uses at most 3 MSBuild nodes.
    [int]$Jobs = $(if ($env:ZEESDR_JOBS) { [int]$env:ZEESDR_JOBS } else { 6 })
)
# Native tools report failure through $LASTEXITCODE (checked after each call); see scripts/build-app.ps1.
$ErrorActionPreference = 'Continue'

if ($Version -notmatch '^(\d+)\.(\d+)\.(\d+)(-[0-9A-Za-z][0-9A-Za-z.-]*)?$') {
    throw "-Version must look like 1.2.3 or 1.2.3-rc.1, not '$Version'"
}
$fileVersion = "$($Matches[1]).$($Matches[2]).$($Matches[3]).0"

$repo = Split-Path -Parent $PSScriptRoot
$outRoot = Join-Path $repo 'out'
$name = "ZeeSDR-$Version-win-x64"
$stage = Join-Path $outRoot $name
$zip = Join-Path $outRoot "$name-portable.zip"
$nativeBin = Join-Path $repo 'build\all-x64-release\bin'
$msbuildNodes = [Math]::Max(1, [Math]::Min(3, [int][Math]::Floor($Jobs / 2)))

function Write-Step([string]$text) { Write-Host "`n=== $text ===" -ForegroundColor Cyan }

# 1. Build -------------------------------------------------------------------------------------------------------
if (-not $NoBuild) {
    Write-Step "Release build (native jobs: $Jobs)"
    $buildArgs = @{ Configuration = 'Release'; Jobs = $Jobs }
    if ($NoNative) { $buildArgs.NoNative = $true }
    & (Join-Path $PSScriptRoot 'build-app.ps1') @buildArgs
}
if (-not (Test-Path (Join-Path $nativeBin 'zeesdr_core.dll'))) {
    throw "native Release build not found in $nativeBin (run without -NoBuild)"
}

# The VC++ redist folder (CRT DLLs) and dumpbin come from the MSVC environment: CI sets it (ilammy/msvc-dev-cmd),
# a dev machine gets it from scripts/devshell.ps1.
if (-not $env:VCToolsRedistDir -or -not (Get-Command dumpbin -ErrorAction SilentlyContinue)) {
    . (Join-Path $PSScriptRoot 'devshell.ps1')
}

# 2. Publish -----------------------------------------------------------------------------------------------------
Write-Step "dotnet publish -> $stage"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
if (Test-Path $zip) { Remove-Item -Force $zip }
New-Item -ItemType Directory -Force $outRoot | Out-Null
# dotnet resolves global.json from the current directory, so run it from app/ for the SDK pin to apply.
Push-Location (Join-Path $repo 'app')
try {
    dotnet publish src/ZeeSDR.App/ZeeSDR.App.csproj -c Release -r win-x64 --self-contained true -p:Platform=x64 `
        "-p:Version=$Version" "-p:FileVersion=$fileVersion" "-p:AssemblyVersion=$fileVersion" `
        "-p:InformationalVersion=$Version" -p:IncludeSourceRevisionInInformationalVersion=false `
        "-m:$msbuildNodes" -o $stage
    if ($LASTEXITCODE -ne 0) { throw "dotnet publish failed ($LASTEXITCODE)" }
}
finally {
    Pop-Location
}

# 3. Complete the folder -----------------------------------------------------------------------------------------
Write-Step 'Completing the app folder'
# NativeBinaries.targets normally brings these; copy anything publish left out so the folder is always complete.
Get-ChildItem (Join-Path $nativeBin '*.dll') | Where-Object { $_.Name -notmatch '^gtest' } | ForEach-Object {
    if (-not (Test-Path (Join-Path $stage $_.Name))) { Copy-Item $_.FullName $stage; Write-Host "  added $($_.Name)" }
}
New-Item -ItemType Directory -Force (Join-Path $stage 'modules') | Out-Null
Get-ChildItem (Join-Path $nativeBin 'modules\*.dll') | ForEach-Object {
    $dst = Join-Path $stage "modules\$($_.Name)"
    if (-not (Test-Path $dst)) { Copy-Item $_.FullName $dst; Write-Host "  added modules\$($_.Name)" }
}
$bandplanSrc = Join-Path $repo 'engine\sdrpp\root\res\bandplans'
New-Item -ItemType Directory -Force (Join-Path $stage 'bandplans') | Out-Null
Get-ChildItem (Join-Path $bandplanSrc '*.json') | ForEach-Object {
    $dst = Join-Path $stage "bandplans\$($_.Name)"
    if (-not (Test-Path $dst)) { Copy-Item $_.FullName $dst; Write-Host "  added bandplans\$($_.Name)" }
}
# Phase 1d: the WinUSB driver helper and the task presets (shipped only once the build has them).
$helper = Join-Path $nativeBin 'zeesdr-driver-helper.exe'
if ((Test-Path $helper) -and -not (Test-Path (Join-Path $stage 'zeesdr-driver-helper.exe'))) {
    Copy-Item $helper $stage; Write-Host '  added zeesdr-driver-helper.exe'
}
$presetSrc = Join-Path $repo 'presets'
if (Test-Path $presetSrc) {
    New-Item -ItemType Directory -Force (Join-Path $stage 'presets') | Out-Null
    Get-ChildItem (Join-Path $presetSrc '*.json') | ForEach-Object {
        $dst = Join-Path $stage "presets\$($_.Name)"
        if (-not (Test-Path $dst)) { Copy-Item $_.FullName $dst; Write-Host "  added presets\$($_.Name)" }
    }
}
# Phase 3a: the starter channel lists and ZeeSDR's own band plans (beside SDR++'s in bandplans\).
foreach ($dir in @('stationlists', 'bandplans')) {
    $src = Join-Path $repo $dir
    if (Test-Path $src) {
        New-Item -ItemType Directory -Force (Join-Path $stage $dir) | Out-Null
        Get-ChildItem (Join-Path $src '*.json') | ForEach-Object {
            $dst = Join-Path $stage "$dir\$($_.Name)"
            if (-not (Test-Path $dst)) { Copy-Item $_.FullName $dst; Write-Host "  added $dir\$($_.Name)" }
        }
    }
}
# The VC++ runtime, app-local, so a PC without the VC++ redistributable still runs ZeeSDR. Only the DLLs some
# shipped binary imports are copied (checked below).
$crtDir = Get-ChildItem (Join-Path $env:VCToolsRedistDir 'x64') -Directory -Filter 'Microsoft.VC14*.CRT' -ErrorAction SilentlyContinue |
    Select-Object -First 1
if (-not $crtDir) { throw "VC++ CRT redist folder not found under $env:VCToolsRedistDir\x64" }
Copy-Item (Join-Path $repo 'LICENSE') (Join-Path $stage 'LICENSE.txt') -Force

# 4. Check imports: every DLL a shipped exe/DLL imports must be in the folder (or modules\ for a module) or be a
# Windows system DLL. VC++ runtime DLLs are never taken from System32: they must ship.
Write-Step 'Checking native imports'
$crtNames = '^(vcruntime140(_1)?|msvcp140(_\d|_atomic_wait|_codecvt_ids)?|concrt140|vcomp140)\.dll$'
$sys32 = Join-Path $env:windir 'System32'
$pes = @(Get-ChildItem $stage -Recurse -Include *.dll, *.exe | Where-Object {
        # Managed assemblies have no native imports worth checking; dumpbin on them lists only mscoree.dll.
        $_.DirectoryName -eq $stage -or $_.DirectoryName -eq (Join-Path $stage 'modules')
    })
$missing = New-Object System.Collections.Generic.List[string]
foreach ($pe in $pes) {
    $deps = & dumpbin /nologo /dependents $pe.FullName | ForEach-Object { $_.Trim() } | Where-Object { $_ -match '^[\w.-]+\.dll$' }
    foreach ($d in $deps) {
        if ($d -match '^(api|ext)-ms-') { continue }
        $local = (Test-Path (Join-Path $pe.DirectoryName $d)) -or (Test-Path (Join-Path $stage $d))
        if ($local) { continue }
        if ($d -match $crtNames) {
            $src = Join-Path $crtDir.FullName $d
            if (-not (Test-Path $src)) { $missing.Add("$($pe.Name) -> $d (not in $($crtDir.FullName))"); continue }
            Copy-Item $src $stage
            Write-Host "  added $d (VC++ runtime, for $($pe.Name))"
            continue
        }
        if (Test-Path (Join-Path $sys32 $d)) { continue }
        $missing.Add("$($pe.Name) -> $d")
    }
}
if ($missing.Count) { throw "unresolved native imports:`n  $($missing -join "`n  ")" }

# 4b. Third-party notices: every shipped DLL/EXE is ZeeSDR's own or has an entry in licenses/third-party.json (ruling
# I3), then THIRD-PARTY-NOTICES.txt is written from that list.
Write-Step 'Third-party notices'
$vcpkgInstalled = Join-Path $repo 'build\all-x64-release\vcpkg_installed'
$vcpkgArgs = if (Test-Path (Join-Path $vcpkgInstalled 'vcpkg\status')) { @('-VcpkgInstalled', $vcpkgInstalled) } else { @() }
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'check-notices.ps1') -Stage $stage @vcpkgArgs
if ($LASTEXITCODE -ne 0) { throw 'check-notices.ps1 found gaps in licenses/third-party.json (listed above)' }
& (Join-Path $PSScriptRoot 'make-notices.ps1') -Stage $stage @vcpkgArgs

$required = @('ZeeSDR.exe', 'ZeeSDR.dll', 'zeesdr_core.dll', 'zeesdr_render.dll', 'Microsoft.WinUI.dll', 'coreclr.dll',
    'ZeeSDR.pri', 'App.xbf', 'MainWindow.xbf', 'Assets\zeesdr.ico', 'LICENSE.txt', 'THIRD-PARTY-NOTICES.txt', 'modules\radio.dll', 'modules\file_source.dll', 'modules\rtl_sdr_source.dll',
    'modules\audio_sink.dll', 'modules\scanner.dll', 'modules\recorder.dll', 'modules\rigctl_server.dll', 'modules\pager_decoder.dll', 'modules\vor_receiver.dll', 'modules\network_sink.dll', 'modules\signal_finder.dll', 'vcruntime140.dll', 'msvcp140.dll',
    'stationlists\marine-vhf.json', 'bandplans\new-zealand.json')
$absent = @($required | Where-Object { -not (Test-Path (Join-Path $stage $_)) })
if ($absent.Count) { throw "the published folder lacks: $($absent -join ', ')" }
if (-not @(Get-ChildItem (Join-Path $stage 'bandplans\*.json')).Count) { throw 'the published folder has no band plans' }

# 5. Self-test the published app ---------------------------------------------------------------------------------
# Run from an unrelated working directory with a fresh config root: the app must find everything through its own
# folder (AppContext.BaseDirectory), never the current directory or the repo.
if (-not $NoSelfTest) {
    Write-Step "Self-test of the published ZeeSDR.exe (adapter: $Adapter)"
    $tmp = Join-Path ([IO.Path]::GetTempPath()) ("zeesdr-pkg-" + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Force $tmp | Out-Null
    $wav = Join-Path $tmp 'zeesdr-pkg_100000000Hz.wav'
    # The same recording the app tests play (app/tests/Shared/IqWavWriter.cs): 2 s at 1.024 MS/s, 16-bit I/Q,
    # a carrier 200 kHz above the 100 MHz centre plus seeded noise.
    if (-not ('ZeeSdrPkg.Wav' -as [type])) {
        Add-Type -TypeDefinition @'
using System; using System.IO;
namespace ZeeSdrPkg {
public static class Wav {
    public static void Write(string path, int rate, double seconds, double toneHz, float amp, float sigma, int seed) {
        long n = (long)Math.Round(rate * seconds); long data = n * 4;
        var rng = new Random(seed); double step = 2 * Math.PI * toneHz / rate;
        using (var f = new BinaryWriter(File.Create(path))) {
            f.Write("RIFF".ToCharArray()); f.Write((uint)(36 + data)); f.Write("WAVEfmt ".ToCharArray());
            f.Write(16u); f.Write((ushort)1); f.Write((ushort)2); f.Write((uint)rate); f.Write((uint)(rate * 4));
            f.Write((ushort)4); f.Write((ushort)16); f.Write("data".ToCharArray()); f.Write((uint)data);
            for (long k = 0; k < n; k++) {
                double ph = step * k % (2 * Math.PI);
                f.Write(Pcm(amp * Math.Cos(ph) + sigma * G(rng))); f.Write(Pcm(amp * Math.Sin(ph) + sigma * G(rng)));
            }
        }
    }
    static short Pcm(double x) { return (short)Math.Round(Math.Max(-1.0, Math.Min(1.0, x)) * 32767.0); }
    static double G(Random r) { double u1 = 1.0 - r.NextDouble(), u2 = r.NextDouble(); return Math.Sqrt(-2.0 * Math.Log(u1)) * Math.Cos(2 * Math.PI * u2); }
}}
'@
    }
    [ZeeSdrPkg.Wav]::Write($wav, 1024000, 2.0, 200000, 0.4, 0.013, 0x2E5DA7)
    $root = Join-Path $tmp 'config'
    $outFile = Join-Path $tmp 'self-test-out.txt'
    $exe = Join-Path $stage 'ZeeSDR.exe'
    $argLine = "--config-root `"$root`" --adapter $Adapter --mute --iq-file `"$wav`" --self-test $SelfTestSeconds --self-test-out `"$outFile`""
    $p = Start-Process -FilePath $exe -ArgumentList $argLine -WorkingDirectory $tmp -PassThru
    if (-not $p.WaitForExit(($SelfTestSeconds + 60) * 1000)) {
        Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
        throw "the published ZeeSDR.exe did not exit within $($SelfTestSeconds + 60) s"
    }
    $code = $p.ExitCode
    if (Test-Path $outFile) { Get-Content $outFile | ForEach-Object { Write-Host "  $_" } }
    if ($code -ne 0) {
        $log = Get-ChildItem (Join-Path $root 'logs') -File -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1
        if ($log) { Write-Host "--- $($log.Name) (tail) ---"; Get-Content $log.FullName -Tail 40 | ForEach-Object { Write-Host "  $_" } }
        throw "the published ZeeSDR.exe self-test failed (exit $code); files kept in $tmp"
    }
    # Nothing may have been written next to the exe (settings and logs live under the config root).
    $stray = @(Get-ChildItem $stage -Recurse -File | Where-Object { $_.LastWriteTime -gt $p.StartTime -and $_.Extension -in '.json', '.log', '.txt' })
    if ($stray.Count) { throw "the self-test wrote into the app folder: $($stray.FullName -join ', ')" }
    Write-Host "  self-test PASS (exit 0)" -ForegroundColor Green
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}

# 6. Portable zip ------------------------------------------------------------------------------------------------
Write-Step "Portable zip -> $zip"
Add-Type -AssemblyName System.IO.Compression.FileSystem
# includeBaseDirectory: the zip unpacks to one ZeeSDR-<ver>-win-x64 folder.
[IO.Compression.ZipFile]::CreateFromDirectory($stage, $zip, [IO.Compression.CompressionLevel]::Optimal, $true)
$results = @($zip)

# 7. Installer ---------------------------------------------------------------------------------------------------
if (-not $NoInstaller) {
    $iscc = @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
        "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe") | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
    if ($iscc) {
        Write-Step "Installer (Inno Setup: $iscc)"
        & $iscc /Qp "/DAppVersion=$Version" "/DAppFileVersion=$fileVersion" "/DAppSourceDir=$stage" "/DOutputDir=$outRoot" `
            (Join-Path $repo 'installer\zeesdr.iss')
        if ($LASTEXITCODE -ne 0) { throw "ISCC failed ($LASTEXITCODE)" }
        $results += Join-Path $outRoot "$name-setup.exe"
    }
    else {
        Write-Host "`nNOTE: Inno Setup 6 (ISCC.exe) not found, so no installer was built. Install it with:" -ForegroundColor Yellow
        Write-Host '  winget install --id JRSoftware.InnoSetup -e --scope user' -ForegroundColor Yellow
    }
}

Write-Step 'Done'
foreach ($r in $results) { Write-Host ("  {0}  ({1:N1} MB)" -f $r, ((Get-Item $r).Length / 1MB)) }
