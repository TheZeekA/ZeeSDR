# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the two source zips that go beside every installer (GPLv3 section 6, plan 5a P11, rulings B1 and I2):
#   <OutDir>\ZeeSDR-<Version>-source.zip              git archive of HEAD (vendored SDR++ tree, vcpkg overlay ports, every
#                                                     build script), plus COMMIT.txt
#   <OutDir>\ZeeSDR-<Version>-third-party-source.zip  the upstream source archives of the vcpkg ports the Release build used,
#                                                     the port recipes (builtin and ZeeSDR's overlays), the vcpkg version,
#                                                     and SOURCES-MANIFEST.txt
#   scripts/package-source.ps1 -Version 0.5.0 -OutDir out [-AllowDirty] [-VcpkgInstalled <dir>] [-NoVcpkgDownloads]
# The third-party zip never copies a whole downloads folder. It runs `vcpkg install --only-downloads` (manifest mode, with
# the overlay ports) for engine/ and render/ so the archives are in $env:VCPKG_ROOT\downloads, then picks, per installed port,
# only the archives whose SHA-512 is listed in <vcpkg_installed>\x64-windows\share\<port>\vcpkg.spdx.json, and fails if any
# is missing. Test-only and host-only tool ports are left out and listed in the manifest with their reason (they come from
# licenses/third-party.json "excluded"). The .NET runtime, the Windows App SDK and the VC++ runtime are not in the zips: they
# are Microsoft redistributables whose versions and source locations are in THIRD-PARTY-NOTICES.txt.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Version,
    [Parameter(Mandatory)][string]$OutDir,
    [switch]$AllowDirty,
    [string]$VcpkgInstalled,
    # Skip the `vcpkg install --only-downloads` step (the archives must already be in the downloads folder).
    [switch]$NoVcpkgDownloads
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'notices-lib.ps1')
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem

if (-not $env:VCPKG_ROOT -or -not (Test-Path (Join-Path $env:VCPKG_ROOT 'downloads'))) {
    throw 'VCPKG_ROOT is not set (or has no downloads folder): the third-party source zip needs the vcpkg checkout the build used.'
}
$vcpkgRoot = (Resolve-Path $env:VCPKG_ROOT).Path
$repo = $script:Repo
$dirty = @(Get-DirtyBuildInputs)
if ($dirty.Count -and -not $AllowDirty) {
    throw "the working tree has uncommitted changes in the build inputs, so the source zip would not match the build (use -AllowDirty to mark the version as dirty):`n  $($dirty -join "`n  ")"
}
$sha = Get-HeadCommit
$describe = (& git -C $repo describe --always --dirty).Trim()
if ($dirty.Count) { $describe = "$describe (dirty: the zip holds HEAD, not the uncommitted changes)" }
New-Item -ItemType Directory -Force $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path
$srcZip = Join-Path $OutDir "ZeeSDR-$Version-source.zip"
$depsZip = Join-Path $OutDir "ZeeSDR-$Version-third-party-source.zip"

# 1. ZeeSDR's own source -----------------------------------------------------------------------------------------------
Write-Host "  source zip: git archive of $($sha.Substring(0, 12))"
if (Test-Path $srcZip) { Remove-Item -Force $srcZip }
& git -C $repo archive --format=zip "--prefix=ZeeSDR-$Version/" -o $srcZip HEAD
if ($LASTEXITCODE -ne 0) { throw "git archive failed ($LASTEXITCODE)" }
$z = [IO.Compression.ZipFile]::Open($srcZip, 'Update')
try {
    $e = $z.CreateEntry("ZeeSDR-$Version/COMMIT.txt")
    $w = New-Object IO.StreamWriter($e.Open(), (New-Object Text.UTF8Encoding($false)))
    $w.Write("commit $sha`nversion $Version`ndescribe $describe`n")
    $w.Dispose()
}
finally { $z.Dispose() }

# 2. The third-party source archives -----------------------------------------------------------------------------------
$vi = Resolve-VcpkgInstalled $VcpkgInstalled
if (-not $vi) { throw 'no vcpkg_installed tree: build the native Release first (build/all-x64-release), or pass -VcpkgInstalled' }
$manifest = Read-NoticeManifest
$vcpkgExe = Join-Path $vcpkgRoot 'vcpkg.exe'
$overlay = Join-Path $repo 'engine\vcpkg-ports'

if (-not $NoVcpkgDownloads) {
    foreach ($root in 'engine', 'render') {
        Write-Host "  vcpkg install --only-downloads ($root)"
        Write-Host "    (vcpkg prints 'CMake Error ... cannot be executed in Download Mode' for ports: expected, as configure is skipped on purpose once the archive is fetched; a missing archive is caught by the SHA-512 check below.)"
        $scratch = Join-Path ([IO.Path]::GetTempPath()) ("zeesdr-vcpkg-dl-" + [Guid]::NewGuid().ToString('N'))
        & $vcpkgExe install --only-downloads --triplet x64-windows "--x-manifest-root=$(Join-Path $repo $root)" `
            "--x-install-root=$scratch" "--overlay-ports=$overlay" 2>&1 | ForEach-Object { Write-Host "    $_" }
        # A failure here (no network) is only fatal if an archive is then missing; the check below says which.
        if ($LASTEXITCODE -ne 0) { Write-Warning "vcpkg install --only-downloads failed for $root ($LASTEXITCODE); relying on the archives already downloaded" }
        Remove-Item -Recurse -Force $scratch -ErrorAction SilentlyContinue
    }
}

$installed = Get-InstalledPorts $vi
$allPorts = @($installed.Keys) + @(Get-ManifestPorts | Where-Object { -not $installed.ContainsKey($_) })
$excluded = @{}
foreach ($e in $manifest.excluded) { if ($e.kind -eq 'vcpkg') { $excluded[$e.name] = $e } }
$known = @{}
foreach ($c in $manifest.components) { if ($c.kind -eq 'vcpkg') { $known[$c.name] = $c } }

# The archives in the downloads folder (top level only, never tools\), by SHA-512.
$downloads = Join-Path $vcpkgRoot 'downloads'
$byHash = @{}
foreach ($f in Get-ChildItem $downloads -File) {
    $byHash[(Get-FileHash -Algorithm SHA512 $f.FullName).Hash.ToLowerInvariant()] = $f
}

$problems = New-Object System.Collections.Generic.List[string]
$picked = New-Object System.Collections.Generic.List[object]
$portDirs = @{}
foreach ($port in ($allPorts | Sort-Object)) {
    if ($excluded.ContainsKey($port)) { continue }
    if (-not $known.ContainsKey($port)) { $problems.Add("vcpkg port '$port' is neither in licenses/third-party.json nor excluded there"); continue }
    $ver = $installed[$port]
    # The recipe: ZeeSDR's overlay first, else the builtin port of the vcpkg checkout the build used.
    $overlayDir = Join-Path $overlay $port
    $dir = if (Test-Path $overlayDir) { $overlayDir } else { Join-Path $vcpkgRoot "ports\$port" }
    $isOverlay = $dir -eq $overlayDir
    if (-not (Test-Path (Join-Path $dir 'vcpkg.json'))) { $problems.Add("port '$port': no recipe at $dir"); continue }
    $pj = Get-Content -Raw -Encoding UTF8 (Join-Path $dir 'vcpkg.json') | ConvertFrom-Json
    $pv = foreach ($k in 'version', 'version-semver', 'version-date', 'version-string') { if ($pj.PSObject.Properties[$k]) { $pj.$k; break } }
    if ($ver -and $pv -ne $ver) { $problems.Add("port '$port': the build used version $ver but the recipe in $dir is $pv") }
    $portDirs[$port] = @{ Dir = $dir; Overlay = $isOverlay }

    $spdxPath = Join-Path $vi "x64-windows\share\$port\vcpkg.spdx.json"
    if (-not (Test-Path $spdxPath)) { $problems.Add("port '$port': $spdxPath not found (the build tree does not match this checkout)"); continue }
    $spdx = Get-Content -Raw -Encoding UTF8 $spdxPath | ConvertFrom-Json
    $any = $false
    foreach ($p in $spdx.packages) {
        $ck = $null
        if ($p.PSObject.Properties['checksums']) { $ck = @($p.checksums | Where-Object { $_.algorithm -eq 'SHA512' })[0] }
        if (-not $ck) { continue }
        $any = $true
        $h = $ck.checksumValue.ToLowerInvariant()
        if (-not $byHash.ContainsKey($h)) {
            $problems.Add("port '$port': the archive for $($p.downloadLocation) (SHA-512 $($h.Substring(0, 16))...) is not in $downloads")
            continue
        }
        $picked.Add([pscustomobject]@{ Port = $port; Version = $ver; File = $byHash[$h]; Url = $p.downloadLocation; Sha512 = $h })
    }
    if (-not $any) { $problems.Add("port '$port': its vcpkg.spdx.json lists no source archive") }
}
if ($problems.Count) {
    $problems | ForEach-Object { Write-Host "  $_" }
    throw "third-party source zip: $($problems.Count) problem(s) (above); nothing was written"
}

# Stage the zip's folder.
$name = "ZeeSDR-$Version-third-party-source"
$work = Join-Path $OutDir ".$name-staging"
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
$root = Join-Path $work $name
New-Item -ItemType Directory -Force (Join-Path $root 'downloads'), (Join-Path $root 'ports'), (Join-Path $root 'overlay-ports'), (Join-Path $root 'vcpkg') | Out-Null
try {
    foreach ($f in ($picked.File | Sort-Object FullName -Unique)) { Copy-Item $f.FullName (Join-Path $root "downloads\$($f.Name)") }
    foreach ($port in $portDirs.Keys) {
        $d = $portDirs[$port]
        $dest = Join-Path $root ($(if ($d.Overlay) { "overlay-ports\$port" } else { "ports\$port" }))
        Copy-Item $d.Dir $dest -Recurse
    }
    # The whole overlay folder too (it is what vcpkg-configuration.json points at), and the manifests and baseline.
    Copy-Item (Join-Path $repo 'engine\vcpkg-configuration.json') (Join-Path $root 'vcpkg\engine-vcpkg-configuration.json')
    Copy-Item (Join-Path $repo 'engine\vcpkg.json') (Join-Path $root 'vcpkg\engine-vcpkg.json')
    Copy-Item (Join-Path $repo 'render\vcpkg-configuration.json') (Join-Path $root 'vcpkg\render-vcpkg-configuration.json')
    Copy-Item (Join-Path $repo 'render\vcpkg.json') (Join-Path $root 'vcpkg\render-vcpkg.json')
    $vcpkgCommit = (& git -C $vcpkgRoot rev-parse HEAD 2>$null)
    $baseline = (Get-Content -Raw (Join-Path $repo 'engine\vcpkg.json') | ConvertFrom-Json).'builtin-baseline'
    $tool = $null
    foreach ($port in $installed.Keys) {
        $sp = Join-Path $vi "x64-windows\share\$port\vcpkg.spdx.json"
        if (-not $tool -and (Test-Path $sp)) {
            $tool = ((Get-Content -Raw -Encoding UTF8 $sp | ConvertFrom-Json).creationInfo.creators | Where-Object { $_ -like 'Tool: vcpkg-*' } | Select-Object -First 1)
        }
    }
    @("vcpkg checkout used by the build (VCPKG_ROOT): $vcpkgCommit",
        "builtin-baseline of engine/vcpkg.json and render/vcpkg.json: $baseline",
        "vcpkg tool: $tool",
        "triplet: x64-windows",
        "",
        "To rebuild the libraries: check out vcpkg at the commit above, then configure ZeeSDR's engine/ and render/ with the",
        "overlay ports in overlay-ports/ (ZeeSDR's own recipes for libvolk and rtlsdr-blog); ports/ holds the builtin recipes",
        "that were used, downloads/ holds the exact source archives (see SOURCES-MANIFEST.txt for their checksums).") -join "`r`n" |
        Set-Content -Encoding UTF8 (Join-Path $root 'vcpkg\VCPKG-VERSION.txt')

    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add("ZeeSDR $Version - third-party source archives (commit $($sha.Substring(0, 12)))")
    $lines.Add('')
    $lines.Add('Each archive below is the exact upstream source a bundled library was built from (vcpkg checks the SHA-512 when it')
    $lines.Add('downloads it; it is verified again here against the build''s vcpkg.spdx.json).')
    $lines.Add('')
    foreach ($pk in ($picked | Sort-Object Port, @{ Expression = { $_.File.Name } })) {
        $sha256 = (Get-FileHash -Algorithm SHA256 $pk.File.FullName).Hash.ToLowerInvariant()
        $lines.Add("downloads\$($pk.File.Name)")
        $lines.Add("  port:     $($pk.Port) $($pk.Version)")
        $lines.Add("  upstream: $($pk.Url)")
        $lines.Add("  size:     $($pk.File.Length) bytes")
        $lines.Add("  SHA-256:  $sha256")
        $lines.Add("  SHA-512:  $($pk.Sha512)")
    }
    $lines.Add('')
    $lines.Add('Left out of the zip (build tools and tests only; none of their code is in ZeeSDR):')
    foreach ($port in ($allPorts | Where-Object { $excluded.ContainsKey($_) } | Sort-Object)) {
        $lines.Add("  $port - $($excluded[$port].reason)")
    }
    $lines.Add('')
    $lines.Add('Not in these zips: the .NET runtime, the Windows App SDK and the Visual C++ runtime. Their versions and source locations')
    $lines.Add('are in THIRD-PARTY-NOTICES.txt.')
    [IO.File]::WriteAllText((Join-Path $root 'SOURCES-MANIFEST.txt'), (($lines -join "`r`n") + "`r`n"), (New-Object Text.UTF8Encoding($true)))

    if (Test-Path $depsZip) { Remove-Item -Force $depsZip }
    [IO.Compression.ZipFile]::CreateFromDirectory($root, $depsZip, [IO.Compression.CompressionLevel]::Optimal, $true)
}
finally { Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue }

Write-Host ("  {0}  ({1:N1} MB)" -f $srcZip, ((Get-Item $srcZip).Length / 1MB))
Write-Host ("  {0}  ({1:N1} MB, {2} archives)" -f $depsZip, ((Get-Item $depsZip).Length / 1MB), @($picked.File | Sort-Object FullName -Unique).Count)
