# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the ZeeSDR app (app/ZeeSDR.sln). Without -NoNative it first builds the native superbuild
# (build/all-x64-<config>), whose bin\ the app copies its DLLs from (app/NativeBinaries.targets).
#   scripts/build-app.ps1 -Configuration Debug|Release [-NoNative]
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Debug',
    [switch]$NoNative,
    # Parallel jobs for the native build (MSBuild gets half). Low by default so the owner's machine stays cool;
    # ZEESDR_JOBS overrides it.
    [int]$Jobs = $(if ($env:ZEESDR_JOBS) { [int]$env:ZEESDR_JOBS } else { 6 })
)
# Native tools report failure through $LASTEXITCODE (checked after each call). 'Stop' would turn their stderr
# into a terminating error under Windows PowerShell 5.1 when the caller redirects 2>&1.
$ErrorActionPreference = 'Continue'
$repo = Split-Path -Parent $PSScriptRoot
$cfg = $Configuration.ToLowerInvariant()

Push-Location $repo
try {
    if (-not $NoNative) {
        . (Join-Path $PSScriptRoot 'devshell.ps1')
        # sccache (when installed; ZEESDR_NO_SCCACHE=1 opts out) caches compiler output across build trees, so a fresh
        # tree or a switched branch recompiles only what changed. MSVC needs embedded debug info (/Z7) for it to work.
        $cacheArgs = @()
        if (-not (Get-Command sccache -ErrorAction SilentlyContinue)) {
            # winget adds sccache to PATH only for new sessions; look in its package folder too.
            $wg = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages'
            $exe = if (Test-Path $wg) { Get-ChildItem $wg -Filter sccache.exe -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1 } else { $null }
            if ($exe) { $env:Path += ";$($exe.DirectoryName)" }
        }
        if ((Get-Command sccache -ErrorAction SilentlyContinue) -and -not $env:ZEESDR_NO_SCCACHE) {
            if (-not $env:SCCACHE_CACHE_SIZE) { $env:SCCACHE_CACHE_SIZE = '20G' }
            $cacheArgs = @('-DCMAKE_C_COMPILER_LAUNCHER=sccache', '-DCMAKE_CXX_COMPILER_LAUNCHER=sccache',
                '-DCMAKE_POLICY_DEFAULT_CMP0141=NEW', '-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded')
        }
        $cacheFile = "build/all-x64-$cfg/CMakeCache.txt"
        $hasLauncher = (Test-Path $cacheFile) -and (Select-String -Path $cacheFile -Pattern '^CMAKE_CXX_COMPILER_LAUNCHER:STRING=sccache' -Quiet)
        if (-not (Test-Path "build/all-x64-$cfg/build.ninja") -or ($cacheArgs.Count -gt 0 -and -not $hasLauncher)) {
            cmake --preset "all-x64-$cfg" @cacheArgs
            if ($LASTEXITCODE -ne 0) { throw "cmake --preset all-x64-$cfg failed ($LASTEXITCODE)" }
        }
        cmake --build "build/all-x64-$cfg" -j $Jobs
        if ($LASTEXITCODE -ne 0) { throw "cmake --build build/all-x64-$cfg failed ($LASTEXITCODE)" }
    }

    # dotnet resolves global.json from the current directory, so run it from app/ for the SDK pin to apply.
    Push-Location (Join-Path $repo 'app')
    try {
        dotnet build ZeeSDR.sln -c $Configuration -p:Platform=x64 "-m:$([Math]::Max(1, [int][Math]::Floor($Jobs / 2)))"
        if ($LASTEXITCODE -ne 0) { throw "dotnet build app/ZeeSDR.sln -c $Configuration failed ($LASTEXITCODE)" }
    }
    finally {
        Pop-Location
    }
}
finally {
    Pop-Location
}
