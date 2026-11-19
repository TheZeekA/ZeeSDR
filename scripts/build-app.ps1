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
        if (-not (Test-Path "build/all-x64-$cfg/build.ninja")) {
            cmake --preset "all-x64-$cfg"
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
