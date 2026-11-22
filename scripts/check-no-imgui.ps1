# SPDX-License-Identifier: GPL-3.0-or-later
# Fails (exit 1) if any file compiled into zeesdr_core or the Phase 0 modules includes, directly or
# through a project header, ImGui, SDR++ gui/*, SmGui, GLFW or OpenGL headers.
# Reads build/<preset>/compile_commands.json (CMAKE_EXPORT_COMPILE_COMMANDS ON).
#   scripts/check-no-imgui.ps1 [-Preset windows-x64-debug] [-BuildDir <dir>]
param(
    [string]$Preset = 'windows-x64-debug',
    [string]$BuildDir = '',
    [string[]]$Targets = @('zeesdr_core', 'zeesdr_support', 'file_source', 'rtl_sdr_source', 'radio', 'audio_sink', 'scanner', 'recorder', 'rigctl_server', 'pager_decoder', 'vor_receiver', 'meteor_demodulator', 'network_sink', 'signal_finder', 'iq_exporter', 'sstv_decoder', 'aprs_decoder', 'satellite_predictor')
)
$ErrorActionPreference = 'Stop'

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $BuildDir) { $BuildDir = Join-Path $repo "build\$Preset" }
$ccPath = Join-Path $BuildDir 'compile_commands.json'
if (-not (Test-Path $ccPath)) {
    Write-Error "No $ccPath; configure with CMAKE_EXPORT_COMPILE_COMMANDS=ON first"
    exit 2
}
$engineRoot = [IO.Path]::GetFullPath((Join-Path $repo 'engine')).TrimEnd('\') + '\'

# A compile database older than the CMake files that define the scanned targets may list the wrong sources.
$ccTime = (Get-Item $ccPath).LastWriteTimeUtc
$stale = @('engine\CMakeLists.txt', 'engine\zeesdr\CMakeLists.txt') |
    ForEach-Object { Join-Path $repo $_ } |
    Where-Object { (Test-Path $_) -and (Get-Item $_).LastWriteTimeUtc -gt $ccTime }
if ($stale) {
    Write-Host "check-no-imgui: compile_commands.json is older than: $($stale -join ', ')"
    Write-Host "  Re-run: cmake --preset $Preset -S engine"
    exit 2
}

$forbidden = @(
    @{ Re = '(?i)imgui';   Why = 'ImGui' },
    @{ Re = '(?i)(^|/)gui/'; Why = 'SDR++ gui/' },
    @{ Re = '(?i)smgui';   Why = 'SmGui' },
    @{ Re = '(?i)glfw';    Why = 'GLFW' },
    @{ Re = '(?i)(^|/)GL/'; Why = 'OpenGL' }
)

function Get-IncludeDirs([string]$command, [string]$cwd) {
    $tokens = [regex]::Matches($command, '"[^"]*"|\S+') | ForEach-Object { $_.Value.Trim('"') }
    $dirs = New-Object System.Collections.Generic.List[string]
    for ($i = 0; $i -lt $tokens.Count; $i++) {
        $t = $tokens[$i]
        $m = [regex]::Match($t, '^[-/](?:external:)?I(.*)$')
        if (-not $m.Success) { continue }
        $p = $m.Groups[1].Value
        if (-not $p -and $i + 1 -lt $tokens.Count) { $i++; $p = $tokens[$i] }
        if (-not $p) { continue }
        if (-not [IO.Path]::IsPathRooted($p)) { $p = Join-Path $cwd $p }
        $dirs.Add([IO.Path]::GetFullPath($p))
    }
    return $dirs
}

$includeCache = @{}
function Get-Includes([string]$file) {
    if ($includeCache.ContainsKey($file)) { return $includeCache[$file] }
    $result = New-Object System.Collections.Generic.List[object]
    $inBlock = $false
    $lineNo = 0
    foreach ($line in [IO.File]::ReadLines($file)) {
        $lineNo++
        $l = $line
        if ($inBlock) {
            $end = $l.IndexOf('*/')
            if ($end -lt 0) { continue }
            $l = $l.Substring($end + 2); $inBlock = $false
        }
        $l = [regex]::Replace($l, '/\*.*?\*/', '')
        $start = $l.IndexOf('/*')
        if ($start -ge 0) { $l = $l.Substring(0, $start); $inBlock = $true }
        $m = [regex]::Match($l, '^\s*#\s*include\s*([<"])([^>"]+)[>"]')
        if ($m.Success) {
            $result.Add([pscustomobject]@{ Line = $lineNo; Quoted = ($m.Groups[1].Value -eq '"'); Name = $m.Groups[2].Value })
        }
    }
    $includeCache[$file] = $result
    return $result
}

function Resolve-Include([string]$name, [bool]$quoted, [string]$fromDir, $incDirs) {
    $cands = @()
    if ($quoted) { $cands += $fromDir }
    $cands += $incDirs
    foreach ($d in $cands) {
        $p = Join-Path $d $name
        if (Test-Path -LiteralPath $p -PathType Leaf) { return [IO.Path]::GetFullPath($p) }
    }
    return $null
}

$entries = Get-Content -Raw $ccPath | ConvertFrom-Json
$targetRe = '(?i)CMakeFiles[\\/](' + (($Targets | ForEach-Object { [regex]::Escape($_) }) -join '|') + ')\.dir[\\/]'
$selected = @($entries | Where-Object { $_.output -match $targetRe -or $_.command -match $targetRe })
if ($selected.Count -eq 0) {
    Write-Error "No compile commands for targets: $($Targets -join ', ')"
    exit 2
}

$offenders = New-Object System.Collections.Generic.List[string]
$seenOffence = @{}
foreach ($e in $selected) {
    $src = [IO.Path]::GetFullPath($(if ([IO.Path]::IsPathRooted($e.file)) { $e.file } else { Join-Path $e.directory $e.file }))
    $incDirs = Get-IncludeDirs $e.command $e.directory
    $visited = @{}
    $queue = New-Object System.Collections.Generic.Queue[string]
    $queue.Enqueue($src); $visited[$src] = $true
    while ($queue.Count -gt 0) {
        $f = $queue.Dequeue()
        foreach ($inc in (Get-Includes $f)) {
            foreach ($rule in $forbidden) {
                if ($inc.Name -match $rule.Re) {
                    $rel = $f.Replace($repo + '\', '')
                    $key = "$($rel):$($inc.Line)"
                    if (-not $seenOffence.ContainsKey($key)) {
                        $seenOffence[$key] = $true
                        $offenders.Add("${rel}:$($inc.Line): #include $($inc.Name)  [$($rule.Why)]")
                    }
                    break
                }
            }
            $r = Resolve-Include $inc.Name $inc.Quoted ([IO.Path]::GetDirectoryName($f)) $incDirs
            if ($r -and $r.StartsWith($engineRoot, [StringComparison]::OrdinalIgnoreCase) -and -not $visited.ContainsKey($r)) {
                $visited[$r] = $true
                $queue.Enqueue($r)
            }
        }
    }
}

if ($offenders.Count -gt 0) {
    Write-Host "check-no-imgui: FAIL ($($offenders.Count) forbidden include(s) in $($selected.Count) compiled files)"
    $offenders | Sort-Object | ForEach-Object { Write-Host "  $_" }
    exit 1
}
Write-Host "check-no-imgui: OK ($($selected.Count) compiled files scanned)"
exit 0
