# SPDX-License-Identifier: GPL-3.0-or-later
# Retakes the README screenshots (docs/images) from the real app. It starts ZeeSDR.exe muted (ZEESDR_TEST_NO_AUDIO=1)
# and without touching any RTL-SDR (ZEESDR_TEST_NO_RTLSDR=1), against throwaway settings folders and synthetic recordings
# (scripts/make-demo-iq.ps1, test-data/decoders), drives it through UI Automation and saves each window with PrintWindow.
# The window is moved to the top-left of the main screen and kept on top while it runs, so run it when nobody needs the PC.
#   scripts/capture-readme-screens.ps1 -Exe <ZeeSDR.exe> [-Work <scratch folder>] [-Out docs/images] [-Only dark,wizard,...]
# Sessions: main (light theme, the default look), dark (one dark-theme capture), wizard, scale, contrast, vor, pager, gain. Finish with scripts/optimize-png.ps1.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Exe,
    [string]$Work = (Join-Path ([IO.Path]::GetTempPath()) 'zeesdr-readme-shots'),
    [string]$Out = (Join-Path (Split-Path -Parent $PSScriptRoot) 'docs\images'),
    [string[]]$Only = @()
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'lib-ui-capture.ps1')
$script:Exe = (Resolve-Path $Exe).Path
$script:OutDir = $Out
New-Item -ItemType Directory -Force $Out, $Work | Out-Null
$repo = Split-Path -Parent $PSScriptRoot
$make = Join-Path $PSScriptRoot 'make-demo-iq.ps1'
$fm = Join-Path $Work 'demo_98000000Hz.wav'
$vor = Join-Path $Work 'vor_113000000Hz.wav'
$pager = Join-Path $Work 'pocsag_150000000Hz.wav'
if (-not (Test-Path $fm)) { & $make -Out $fm }
if (-not (Test-Path $vor)) { & $make -Out $vor -Kind vor -Radial 135 -Seconds 12 }
Copy-Item (Join-Path $repo 'test-data\decoders\pocsag-synthetic-48k.wav') $pager -Force
$rec = Join-Path $Work 'recordings'

function Want([string]$s) { return ($Only.Count -eq 0) -or ($Only -contains $s) }
function New-Config([string]$Name, [string]$Theme, [bool]$FirstRunDone = $true, [string]$Extra = '') {
    $cfg = Join-Path $Work $Name
    Remove-Item -Recurse -Force $cfg -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $cfg | Out-Null
    $done = if ($FirstRunDone) { 'true' } else { 'false' }
    "{`"version`":1,`"display`":{`"theme`":`"$Theme`",`"bandPlan`":`"New Zealand`"},`"firstRunCompleted`":$done$Extra}" |
        Set-Content (Join-Path $cfg 'shell.json')
    $bm = @{ version = 1; lists = @(@{ name = 'Demo stations'; shown = $true; color = '#22D3EE'; bookmarks = @(
        @{ name = 'Demo Radio One'; frequency = 97200000; bandwidth = 150000; mode = 'WFM' },
        @{ name = 'Demo Radio Two'; frequency = 97650000; bandwidth = 150000; mode = 'WFM' },
        @{ name = 'Demo Radio Three'; frequency = 98100000; bandwidth = 150000; mode = 'WFM' },
        @{ name = 'Demo Radio Four'; frequency = 98550000; bandwidth = 150000; mode = 'WFM' }) }) }
    # Never record into the real Documents folder: point the recorder at a throwaway folder.
    New-Item -ItemType Directory -Force (Join-Path $cfg 'engine') | Out-Null
    New-Item -ItemType Directory -Force $rec | Out-Null
    @{ Recorder = @{ audioStream = ''; folder = $rec; ignoreSilence = $false; mode = 'audio'; nameTemplate = '$t_$y-$M-$d_$h-$m-$s_$f_$n'; sampleType = 'int16'; stereo = $true; timezone = 'local' } } |
        ConvertTo-Json -Depth 4 | Set-Content (Join-Path $cfg 'engine\recorder_config.json')
    $bm | ConvertTo-Json -Depth 6 | Set-Content (Join-Path $cfg 'bookmarks.json')
    return $cfg
}
$W = 1900; $H = 1340
$panel = @(0, 72, 484, ($H - 72 - 50))   # side panel crop (x, y, w, h)

# ---------------------------------------------------------------------------------------------------------------------
if (Want 'main') {
    Write-Host 'session dark'
    $cfg = New-Config 'cfg-main' 'light'
    Start-ZeeSdr @('--config-root', $cfg, '--skip-onboarding', '--mute', '--iq-file', $fm) $W $H
    Use-Ui (Find-Ui 'StartButton') | Out-Null
    Start-Sleep -Seconds 4

    Step 'collapsed panel' { Save-Shot 'side-panel-collapsed' -Settle 600 }

    Step 'bookmarks' {
        Open-Section 'Bookmarks' | Out-Null
        Save-Shot 'bookmarks-lists' -Crop $panel
    }
    Step 'starter lists' {
        Use-Ui (Find-Ui 'BookmarkMore') | Out-Null
        Start-Sleep -Milliseconds 800
        $mc = New-Object System.Windows.Automation.PropertyCondition ($AE::ControlTypeProperty, [System.Windows.Automation.ControlType]::MenuItem)
        $items = $script:Root.FindAll([System.Windows.Automation.TreeScope]::Descendants, $mc)
        foreach ($m in $items) { Write-Host "  menu item: $($m.Current.Name) [$($m.Current.AutomationId)]" }
        foreach ($m in $items) {
            if ($m.Current.Name -like '*starter*' -or $m.Current.AutomationId -like '*Starter*') {
                $inv = $null
                if ($m.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern, [ref]$inv)) { $inv.Invoke() }
                break
            }
        }
        Start-Sleep -Milliseconds 1200
        if (Find-Ui 'StarterListsDialog' 2) { Save-Shot 'starter-lists' } else { Write-Host '  (starter lists dialog not found)'; Dismiss }
        Close-Dialog
    }
    Step 'find stations' {
        Open-Section 'Bookmarks' | Out-Null
        $f = Find-Ui 'BookmarkFindStations' 2
        if (-not $f) { Use-Ui (Find-Ui 'BookmarkMore') | Out-Null; Start-Sleep -Milliseconds 600; $f = Find-Ui 'BookmarkFindStations' 3 }
        if (-not $f) { Write-Host '  (find stations button not found)' }
        if (Use-Ui $f) {
            Start-Sleep -Seconds 1
            Save-Shot 'find-stations-start'
            Use-Ui (Find-Ui 'FindStationsStart' 3) | Out-Null
            $deadline = (Get-Date).AddSeconds(60)
            do { Start-Sleep -Seconds 2 } while ((Get-Date) -lt $deadline -and -not (Find-Ui 'FindStationsSave' 1))
            Save-Shot 'find-stations-results'
            Close-Dialog
        }
    }
    Close-Section 'Bookmarks'

    Step 'hero' {
        Open-Section 'Radio' | Out-Null
        Save-Shot 'main-dark-simple'
        Close-Section 'Radio'
    }
    Step 'preset dropdown' {
        $p = Find-Ui 'PresetPicker'
        $pat = $null
        if ($p.TryGetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern, [ref]$pat)) { $pat.Expand() }
        Start-Sleep -Milliseconds 900
        Save-Shot 'preset-picker' -FromScreen
        Dismiss
    }
    Step 'command palette' {
        Use-Ui (Find-Ui 'PaletteButton') | Out-Null
        Start-Sleep -Milliseconds 700
        $box = Find-Ui 'PaletteBox' 3
        if ($box) { Set-UiText $box 'record' | Out-Null }
        Save-Shot 'command-palette'
        Dismiss
    }

    Set-Tier 'Advanced'
    Step 'noise reduction' {
        Open-Section 'Radio' | Out-Null
        Select-Option (Get-Setting 'Radio/noiseReduction' 'ComboBox') 'Medium' | Out-Null
        Start-Sleep -Milliseconds 800
        Save-Shot 'noise-reduction' -Crop $panel
        $help = Find-Ui 'SettingHelp' 2
        $sq = Find-Ui 'Setting:Radio/squelchEnabled' 2
        if ($sq) {
            $hc = New-Object System.Windows.Automation.PropertyCondition ($AE::AutomationIdProperty, 'SettingHelp')
            $hb = $sq.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $hc)
            if ($hb) { Use-Ui $hb | Out-Null; Start-Sleep -Milliseconds 900; Save-Shot 'help-flyout' -FromScreen; Dismiss }
        }
        Close-Section 'Radio'
    }
    Step 'display' {
        Open-Section 'Display' | Out-Null
        Save-Shot 'section-display' -Crop $panel
        foreach ($p in 'Viridis', 'Ember', 'Ocean') {
            if (Select-Option (Get-Setting 'app.display/palette' 'ComboBox') $p) {
                Start-Sleep -Milliseconds 900
                Save-Shot "palette-$($p.ToLower())" -Crop @(490, 72, ($W - 490), 700)
            }
        }
        Select-Option (Get-Setting 'app.display/palette' 'ComboBox') 'Aurora' | Out-Null
        Close-Section 'Display'
    }
    Step 'recorder' {
        Open-Section 'Recorder' | Out-Null
        $start = Get-Setting 'Recorder/start' 'Button'
        Use-Ui $start | Out-Null
        Start-Sleep -Seconds 3
        Save-Shot 'recorder-recording' -Crop $panel
        Use-Ui (Get-Setting 'Recorder/stop' 'Button') | Out-Null
        Start-Sleep -Seconds 2
        Save-Shot 'recorder' -Crop $panel
        Close-Section 'Recorder'
    }
    Step 'signals' {
        Open-Section 'Signals' | Out-Null
        Use-Ui (Find-Ui 'SignalsToggle') | Out-Null
        Start-Sleep -Seconds 6
        Save-Shot 'signal-finder'
        Save-Shot 'signals-list' -Crop $panel
        Close-Section 'Signals'
    }
    foreach ($sec in 'Scanner', 'Decoders', 'Connections', 'General', 'Audio', 'Source') {
        Step $sec {
            Open-Section $sec | Out-Null
            if ($sec -eq 'Connections') { Scroll-To 'ConnectionTool:Rigctl Server' }
            Save-Shot ("section-" + $sec.ToLower()) -Crop $panel
            if ($sec -eq 'Connections') { Scroll-To 'ConnectionTool:IQ Exporter'; Save-Shot 'section-connections-iq' -Crop $panel }
            if ($sec -eq 'Connections') {
                $allow = Get-Setting 'Rigctl Server/allowLan'
                if (Use-Ui $allow) {
                    Start-Sleep -Milliseconds 1200
                    Save-Shot 'lan-warning'
                    Use-Ui (Find-Ui 'LanWarningCancel' 3) | Out-Null
                }
            }
            Close-Section $sec
        }
    }
    Step 'about' {
        Use-Ui (Find-Ui 'AboutButton') | Out-Null
        Start-Sleep -Milliseconds 1200
        Save-Shot 'about'
        Dismiss
    }
    Stop-ZeeSdr
}

# ---------------------------------------------------------------------------------------------------------------------
if (Want 'find') {
    Write-Host 'session find'
    $cfg = New-Config 'cfg-find' 'light'
    Start-ZeeSdr @('--config-root', $cfg, '--skip-onboarding', '--mute', '--iq-file', $fm) $W $H
    Use-Ui (Find-Ui 'StartButton') | Out-Null
    Start-Sleep -Seconds 4
    Step 'find' {
        Open-Section 'Bookmarks' | Out-Null
        Use-Ui (Find-Ui 'BookmarkMore') | Out-Null
        Start-Sleep -Milliseconds 800
        Use-Ui (Find-Ui 'BookmarkFindStations' 3) | Out-Null
        Start-Sleep -Seconds 1
        Use-Ui (Find-Ui 'FindStationsStart' 3) | Out-Null
        $deadline = (Get-Date).AddSeconds(90)
        do { Start-Sleep -Seconds 2 } while ((Get-Date) -lt $deadline -and -not (Find-Ui 'FindStationsSave' 1))
        # The made-up signals carry no RDS, so the decoder may read noise as a one-letter "name": rename those rows by hand,
        # which is what the dialog is for.
        $res = Find-Ui 'FindStationsResults' 3
        $ec = New-Object System.Windows.Automation.PropertyCondition ($AE::ControlTypeProperty, [System.Windows.Automation.ControlType]::Edit)
        $n = 0
        foreach ($e in $res.FindAll([System.Windows.Automation.TreeScope]::Descendants, $ec)) {
            $vp = $null
            if ($e.TryGetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern, [ref]$vp) -and $vp.Current.Value.Length -lt 4) {
                $n++; $vp.SetValue("Demo Radio " + @('One', 'Two', 'Three', 'Four', 'Five', 'Six', 'Seven', 'Eight')[$n - 1])
            }
        }
        Save-Shot 'find-stations-results'
        Close-Dialog
    }
    Stop-ZeeSdr
}
if (Want 'dark') {
    Write-Host 'session light'
    $cfg = New-Config 'cfg-dark' 'dark'
    Start-ZeeSdr @('--config-root', $cfg, '--skip-onboarding', '--mute', '--iq-file', $fm) $W $H
    Use-Ui (Find-Ui 'StartButton') | Out-Null
    Start-Sleep -Seconds 4
    Step 'light' {
        Open-Section 'Bookmarks' | Out-Null
        Save-Shot 'main-dark'
    }
    Stop-ZeeSdr
}

# ---------------------------------------------------------------------------------------------------------------------
if (Want 'wizard') {
    Write-Host 'session wizard'
    $cfg = New-Config 'cfg-wizard' 'light' $false
    Start-ZeeSdr @('--config-root', $cfg, '--mute', '--iq-file', $fm) 1500 950
    Start-Sleep -Seconds 2
    $i = 1
    foreach ($n in 1..6) {
        Save-Shot ("wizard-$i")
        $next = Find-Ui 'WizardNext' 2
        if (-not $next) { break }
        Use-Ui $next | Out-Null
        Start-Sleep -Milliseconds 1500
        $i++
    }
    Stop-ZeeSdr
}

# ---------------------------------------------------------------------------------------------------------------------
if (Want 'scale') {
    Write-Host 'session scale'
    $cfg = New-Config 'cfg-scale' 'light'
    Start-ZeeSdr @('--config-root', $cfg, '--skip-onboarding', '--mute', '--iq-file', $fm, '--text-scale', '2.0') $W $H
    Use-Ui (Find-Ui 'StartButton') | Out-Null
    Start-Sleep -Seconds 4
    Step 'scale' { Open-Section 'Radio' | Out-Null; Save-Shot 'text-200' }
    Stop-ZeeSdr
}

if (Want 'contrast') {
    Write-Host 'session contrast'
    $cfg = New-Config 'cfg-contrast' 'light'
    Start-ZeeSdr @('--config-root', $cfg, '--skip-onboarding', '--mute', '--iq-file', $fm, '--high-contrast-test') $W $H
    Use-Ui (Find-Ui 'StartButton') | Out-Null
    Start-Sleep -Seconds 4
    Step 'contrast' { Open-Section 'Bookmarks' | Out-Null; Save-Shot 'high-contrast' }
    Stop-ZeeSdr
}

# ---------------------------------------------------------------------------------------------------------------------
if (Want 'vor') {
    Write-Host 'session vor'
    $cfg = New-Config 'cfg-vor' 'light'
    Start-ZeeSdr @('--config-root', $cfg, '--skip-onboarding', '--mute', '--iq-file', $vor) $W $H
    Use-Ui (Find-Ui 'StartButton') | Out-Null
    Start-Sleep -Seconds 2
    Step 'vor' {
        $f = Find-Ui 'FrequencyBox'
        Set-UiText $f '113.01M' | Out-Null
        Send-Keys '{ENTER}'
        Select-Option (Find-Ui 'ModePicker') 'AM' | Out-Null
        Set-Tier 'Advanced'
        Open-Section 'Decoders' | Out-Null
        Use-Ui (Find-Ui 'DecoderToggle:VOR Receiver' 4) | Out-Null
        Start-Sleep -Seconds 8
        Save-Shot 'vor-compass'
    }
    Stop-ZeeSdr
}

if (Want 'pager') {
    Write-Host 'session pager'
    $cfg = New-Config 'cfg-pager' 'light'
    Start-ZeeSdr @('--config-root', $cfg, '--skip-onboarding', '--mute', '--iq-file', $pager) $W $H
    Use-Ui (Find-Ui 'StartButton') | Out-Null
    Start-Sleep -Seconds 2
    Step 'pager' {
        # tune onto the page (12.5 kHz above the recording's centre) with a double-click on the waterfall
        $wf = Find-Ui 'WaterfallView'
        $r = $wf.Current.BoundingRectangle
        [Win]::Click([int]($r.X + $r.Width * 0.76), [int]($r.Y + $r.Height * 0.5), $true)
        Start-Sleep -Seconds 1
        Set-Tier 'Advanced'
        Open-Section 'Decoders' | Out-Null
        Use-Ui (Find-Ui 'DecoderToggle:Pager Decoder' 4) | Out-Null
        Start-Sleep -Milliseconds 1200
        Save-Shot 'pager-notice'
        $ok = Find-All 'I understand' 'Button' | Select-Object -First 1
        if (-not (Use-Ui $ok)) { Click-Ui $ok }
        Start-Sleep -Seconds 6
        Save-Shot 'pager-decoder'
    }
    Stop-ZeeSdr
}

if (Want 'gain') {
    Write-Host 'session gain'
    $cfg = New-Config 'cfg-gain' 'light'
    Start-ZeeSdr @('--config-root', $cfg, '--skip-onboarding', '--mute', '--source', 'RTL-SDR') $W $H
    Start-Sleep -Seconds 2
    Step 'gain' { Save-Shot 'toolbar-gain' -Crop @(0, 0, ($W - 100), 76) }
    Stop-ZeeSdr
}
Write-Host 'done'










