# SPDX-License-Identifier: GPL-3.0-or-later
# Shared helpers for check-notices.ps1, make-notices.ps1 and package-source.ps1 (dot-sourced).
# licenses/third-party.json is the one curated list: "components" (one entry per shipped component) and "excluded"
# (build-only, test-only and host-only dependencies, each with its reason).

$script:Repo = Split-Path -Parent $PSScriptRoot
$script:ManifestPath = Join-Path $script:Repo 'licenses\third-party.json'

function Read-NoticeManifest([string]$Path = $script:ManifestPath) {
    if (-not (Test-Path $Path)) { throw 'licenses/third-party.json not found' }
    $raw = Get-Content -Raw -Encoding UTF8 $Path
    try { $m = $raw | ConvertFrom-Json } catch { throw "licenses/third-party.json is not valid JSON: $($_.Exception.Message)" }
    if (-not $m.PSObject.Properties['components'] -or -not $m.PSObject.Properties['excluded']) {
        throw 'licenses/third-party.json needs "components" and "excluded" arrays'
    }
    return $m
}

# A manifest field that may be absent, a string or an array, as an array.
function Get-Field($obj, [string]$name) {
    $p = $obj.PSObject.Properties[$name]
    if ($null -eq $p -or $null -eq $p.Value) { return @() }
    return @($p.Value)
}

# The module DLL names: every zeesdr_module(<name>) call in engine/CMakeLists.txt (ZEESDR_MODULE_TARGETS is built from
# them). A source-level read, so the check needs no configured build tree.
function Get-OwnModuleNames {
    $cm = Get-Content -Raw (Join-Path $script:Repo 'engine\CMakeLists.txt')
    $names = [regex]::Matches($cm, '(?m)^\s*zeesdr_module\(\s*([A-Za-z0-9_]+)\s*\)') | ForEach-Object { $_.Groups[1].Value }
    if (-not $names) { throw 'no zeesdr_module(...) calls found in engine/CMakeLists.txt' }
    return @($names)
}

# Ruling I3: only DLLs named after the module targets, zeesdr_core, zeesdr_render and ZeeSDR* are ZeeSDR's own.
# Every other DLL or EXE must match a manifest entry.
function Test-OwnBinary([string]$relPath, [string[]]$moduleNames) {
    $leaf = [IO.Path]::GetFileName($relPath)
    $stem = [IO.Path]::GetFileNameWithoutExtension($relPath)
    if ($leaf -like 'ZeeSDR*') { return $true }            # -like is case-insensitive: zeesdr-driver-helper.exe too
    if ($stem -in @('zeesdr_core', 'zeesdr_render')) { return $true }
    if ($leaf -like '*.dll' -and $stem -in $moduleNames) { return $true }
    return $false
}

# A pattern without a path separator matches the file name anywhere; one with a separator matches the whole relative path.
function Test-FileGlob([string]$relPath, [string]$glob) {
    $rel = $relPath -replace '/', '\'
    $g = $glob -replace '/', '\'
    if ($g.Contains('\')) { return $rel -like $g }
    return [IO.Path]::GetFileName($rel) -like $g
}

function Find-Component($manifest, [string]$relPath) {
    foreach ($c in $manifest.components) {
        foreach ($g in (Get-Field $c 'files')) { if (Test-FileGlob $relPath $g) { return $c } }
    }
    return $null
}

# The installed vcpkg tree (vcpkg_installed) of a build: the explicit one, else the Release build's, else Debug's.
function Resolve-VcpkgInstalled([string]$explicit) {
    if ($explicit) { return $explicit }
    foreach ($cfg in 'release', 'debug') {
        $d = Join-Path $script:Repo "build\all-x64-$cfg\vcpkg_installed"
        if (Test-Path (Join-Path $d 'vcpkg\status')) { return $d }
    }
    return $null
}

# Port names a manifest (engine/vcpkg.json, render/vcpkg.json) asks for.
function Get-ManifestPorts {
    $ports = New-Object System.Collections.Generic.List[string]
    foreach ($f in 'engine\vcpkg.json', 'render\vcpkg.json') {
        $j = Get-Content -Raw -Encoding UTF8 (Join-Path $script:Repo $f) | ConvertFrom-Json
        foreach ($d in $j.dependencies) {
            $n = if ($d -is [string]) { $d } else { $d.name }
            if ($n -and -not $ports.Contains($n)) { $ports.Add($n) }
        }
    }
    return $ports.ToArray()
}

# Installed ports (name, version) from <vcpkg_installed>\vcpkg\status.
function Get-InstalledPorts([string]$vcpkgInstalled) {
    $status = Join-Path $vcpkgInstalled 'vcpkg\status'
    $out = @{}
    $name = $null; $ver = $null; $inst = $false; $feature = $false
    $flush = {
        if ($name -and $inst -and -not $feature) { $out[$name] = $ver }
    }
    foreach ($line in (Get-Content $status)) {
        if ($line -eq '') { & $flush; $name = $null; $ver = $null; $inst = $false; $feature = $false; continue }
        if ($line -match '^Package: (.+)$') { $name = $Matches[1] }
        elseif ($line -match '^Version: (.+)$') { $ver = $Matches[1] }
        elseif ($line -match '^Feature: ') { $feature = $true }
        elseif ($line -match '^Status: .* installed$') { $inst = $true }
    }
    & $flush
    return $out
}

# Direct NuGet package references of the shipped app projects (app/src/**/*.csproj), with the central version.
function Get-NuGetDirect {
    $props = [xml](Get-Content -Raw (Join-Path $script:Repo 'app\Directory.Packages.props'))
    $versions = @{}
    foreach ($pv in $props.SelectNodes('//PackageVersion')) { $versions[$pv.GetAttribute('Include')] = $pv.GetAttribute('Version') }
    $out = @{}
    foreach ($proj in Get-ChildItem (Join-Path $script:Repo 'app\src') -Recurse -Filter *.csproj) {
        $x = [xml](Get-Content -Raw $proj.FullName)
        foreach ($pr in $x.SelectNodes('//PackageReference')) {
            $n = $pr.GetAttribute('Include')
            if ($n) { $out[$n] = $versions[$n] }
        }
    }
    return $out
}

# Every package the shipped app restores (direct and transitive), from obj\project.assets.json; empty when not restored.
function Get-NuGetRestored {
    $f = Join-Path $script:Repo 'app\src\ZeeSDR.App\obj\project.assets.json'
    $out = @{}
    if (Test-Path $f) {
        $a = Get-Content -Raw $f | ConvertFrom-Json
        foreach ($l in $a.libraries.PSObject.Properties) {
            if ($l.Value.type -eq 'package' -and $l.Name -match '^(.+?)/(.+)$') { $out[$Matches[1]] = $Matches[2] }
        }
    }
    return $out
}

# The folders and files a build reads. A dirty-tree check covers only these (ruling M6), so notes, docs and scratch files
# elsewhere in the repo never block a release.
$script:BuildInputs = @('app', 'engine', 'render', 'scripts', 'installer', 'licenses', 'presets', 'stationlists', 'bandplans',
    'palettes', 'assets', 'tools', 'CMakeLists.txt', 'CMakePresets.json', 'LICENSE', '.gitattributes')

# `git status` lines (modified, staged or untracked, ignored files excluded) inside the build inputs; empty = clean.
function Get-DirtyBuildInputs {
    $paths = @($script:BuildInputs | Where-Object { Test-Path (Join-Path $script:Repo $_) })
    $lines = & git -C $script:Repo status --porcelain=v1 --untracked-files=all -- @paths
    if ($LASTEXITCODE -ne 0) { throw "git status failed ($LASTEXITCODE)" }
    return @($lines | Where-Object { $_ })
}

function Get-HeadCommit { (& git -C $script:Repo rev-parse HEAD).Trim() }
