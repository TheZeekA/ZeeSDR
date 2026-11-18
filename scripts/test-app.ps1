# SPDX-License-Identifier: GPL-3.0-or-later
# Runs the app test suites (app/ZeeSDR.sln) against an existing build (scripts/build-app.ps1 first).
#   scripts/test-app.ps1 -Configuration Debug|Release [-Filter <expr>]
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Debug',
    [string]$Filter
)
# Native tools report failure through $LASTEXITCODE (checked after each call). 'Stop' would turn their stderr
# into a terminating error under Windows PowerShell 5.1 when the caller redirects 2>&1.
$ErrorActionPreference = 'Continue'
$repo = Split-Path -Parent $PSScriptRoot

# dotnet resolves global.json from the current directory, so run it from app/ for the SDK pin to apply.
Push-Location (Join-Path $repo 'app')
try {
    $testArgs = @(
        'test', 'ZeeSDR.sln',
        '-c', $Configuration,
        '-p:Platform=x64',
        '--no-build',
        '--settings', 'tests/zeesdr.runsettings',
        '--blame-hang-timeout', '5m',
        '--blame-hang-dump-type', 'mini',
        '--logger', 'console;verbosity=normal'
    )
    if ($Filter) { $testArgs += @('--filter', $Filter) }

    & dotnet @testArgs
    if ($LASTEXITCODE -ne 0) { throw "dotnet test app/ZeeSDR.sln -c $Configuration failed ($LASTEXITCODE)" }
}
finally {
    Pop-Location
}
