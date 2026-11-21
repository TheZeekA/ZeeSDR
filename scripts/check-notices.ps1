# SPDX-License-Identifier: GPL-3.0-or-later
# Third-party notices coverage check (plan 5a P17, Task 3). Exits 0, or 1 with one line per gap.
#   scripts/check-notices.ps1 [-Stage <app folder>] [-VcpkgInstalled <vcpkg_installed dir>] [-Manifest <json>]
# Source-only mode (no -Stage; the CTest entry Notices.CoverEveryDependency) checks that:
#   - licenses/third-party.json parses, every entry has its fields and every licence text file exists;
#   - every vcpkg port the two manifests ask for, and (when a build exists) every installed port incl. transitive ones
#     such as libusb, has an entry or is listed in "excluded" with its reason;
#   - every NuGet package the shipped app references (direct, and transitive when restored) has an entry or an exclusion,
#     and a direct package's version equals app/Directory.Packages.props;
#   - the vendored trees (engine/sdrpp, its json.hpp) have an entry.
# With -Stage it also checks that every shipped *.dll and *.exe is ZeeSDR's own (ruling I3: zeesdr_core, zeesdr_render,
# ZeeSDR*, and the DLLs named after the zeesdr_module() targets) or matches the "files" of an entry, and that no vcpkg
# entry names files that did not ship.
# The .NET runtime pack's LICENSE.TXT and THIRD-PARTY-NOTICES.TXT are committed copies under licenses/texts/ (taken from
# <global-packages>\microsoft.netcore.app.runtime.win-x64\<ver>\ when the version was bumped; the path comes from
# `dotnet nuget locals global-packages --list`), so generation never reads the NuGet cache.
[CmdletBinding()]
param([string]$Stage, [string]$VcpkgInstalled, [string]$Manifest)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'notices-lib.ps1')

$gaps = New-Object System.Collections.Generic.List[string]
try {
    $m = if ($Manifest) { Read-NoticeManifest $Manifest } else { Read-NoticeManifest }
}
catch {
    Write-Host $_.Exception.Message
    exit 1
}

# 1. The manifest itself ---------------------------------------------------------------------------------------------
$seen = @{}
foreach ($c in $m.components) {
    foreach ($f in 'name', 'version', 'spdx', 'homepage', 'source', 'kind', 'text') {
        if (-not $c.PSObject.Properties[$f] -or -not $c.$f) { $gaps.Add("manifest entry '$($c.name)' has no '$f'") }
    }
    if ($c.PSObject.Properties['kind'] -and $c.kind -notin 'vcpkg', 'nuget', 'vendored', 'runtime') { $gaps.Add("manifest entry '$($c.name)' has unknown kind '$($c.kind)'") }
    if ($seen.ContainsKey($c.name)) { $gaps.Add("manifest entry '$($c.name)' appears twice") }
    $seen[$c.name] = $true
    if (-not $c.PSObject.Properties['files']) { $gaps.Add("manifest entry '$($c.name)' has no 'files' array (use [] for none)") }
    foreach ($t in (Get-Field $c 'text')) {
        if ($t -ne 'vcpkg' -and -not (Test-Path (Join-Path $script:Repo $t))) { $gaps.Add("manifest entry '$($c.name)': licence text '$t' not found") }
    }
}
foreach ($e in $m.excluded) {
    if (-not $e.reason) { $gaps.Add("exclusion '$($e.name)' has no reason") }
}
function Test-Covered([string]$kind, [string]$name) {
    foreach ($c in $m.components) { if ($c.kind -eq $kind -and $c.name -eq $name) { return $true } }
    foreach ($e in $m.excluded) { if ($e.kind -eq $kind -and $e.name -eq $name) { return $true } }
    return $false
}

# 2. vcpkg ports -----------------------------------------------------------------------------------------------------
$ports = New-Object System.Collections.Generic.List[string]
Get-ManifestPorts | ForEach-Object { $ports.Add($_) }
$vi = Resolve-VcpkgInstalled $VcpkgInstalled
if ($vi) { (Get-InstalledPorts $vi).Keys | ForEach-Object { if (-not $ports.Contains($_)) { $ports.Add($_) } } }
foreach ($p in $ports) {
    if (-not (Test-Covered 'vcpkg' $p)) { $gaps.Add("vcpkg port '$p' has no entry in licenses/third-party.json") }
}

# 3. NuGet packages --------------------------------------------------------------------------------------------------
$direct = Get-NuGetDirect
foreach ($n in $direct.Keys) {
    if (-not (Test-Covered 'nuget' $n)) { $gaps.Add("NuGet package '$n' has no entry in licenses/third-party.json"); continue }
    $c = $m.components | Where-Object { $_.kind -eq 'nuget' -and $_.name -eq $n } | Select-Object -First 1
    if ($c -and $direct[$n] -and $c.version -ne $direct[$n]) { $gaps.Add("NuGet package '$n': manifest says $($c.version), Directory.Packages.props says $($direct[$n])") }
}
$restored = Get-NuGetRestored
foreach ($n in $restored.Keys) {
    if (-not (Test-Covered 'nuget' $n)) { $gaps.Add("restored NuGet package '$n' has no entry in licenses/third-party.json") }
}

# 4. Vendored trees --------------------------------------------------------------------------------------------------
foreach ($v in 'engine/sdrpp', 'engine/sdrpp/core/src/json.hpp') {
    if (-not (Test-Path (Join-Path $script:Repo $v))) { continue }
    $hit = $m.components | Where-Object { $_.kind -eq 'vendored' -and ((Get-Field $_ 'paths') -contains $v) }
    if (-not $hit) { $gaps.Add("vendored tree '$v' has no entry in licenses/third-party.json") }
}

# 5. The shipped binaries --------------------------------------------------------------------------------------------
if ($Stage) {
    if (-not (Test-Path $Stage)) { $gaps.Add("stage folder '$Stage' not found") }
    else {
        $stageFull = (Resolve-Path $Stage).Path.TrimEnd('\')
        $modules = Get-OwnModuleNames
        $matched = @{}
        foreach ($f in Get-ChildItem $stageFull -Recurse -File | Where-Object { $_.Extension -in '.dll', '.exe' }) {
            $rel = $f.FullName.Substring($stageFull.Length + 1)
            if (Test-OwnBinary $rel $modules) { continue }
            $c = Find-Component $m $rel
            if (-not $c) { $gaps.Add("shipped file '$rel' is not ZeeSDR's own and matches no entry's files in licenses/third-party.json"); continue }
            $matched[$c.name] = $true
        }
        foreach ($c in $m.components) {
            if ($c.kind -eq 'vcpkg' -and @(Get-Field $c 'files').Count -gt 0 -and -not $matched.ContainsKey($c.name)) {
                $gaps.Add("manifest entry '$($c.name)' lists files ($((Get-Field $c 'files') -join ', ')) but none shipped")
            }
        }
    }
}

if ($gaps.Count) {
    $gaps | ForEach-Object { Write-Host $_ }
    Write-Host "check-notices: $($gaps.Count) gap(s)"
    exit 1
}
Write-Host 'check-notices: OK'
exit 0
