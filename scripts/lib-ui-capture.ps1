# SPDX-License-Identifier: GPL-3.0-or-later
# Helpers for scripts/capture-readme-screens.ps1: start ZeeSDR.exe muted and without hardware, find controls through UI
# Automation by AutomationId, click them, and save window pictures. Dot-source it.
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing, System.Windows.Forms
Add-Type -ReferencedAssemblies System.Drawing -Language CSharp -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class Win
{
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr h, int x, int y, int w, int hgt, bool repaint);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int hgt, uint flags);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    public static void Focus(IntPtr h) { keybd_event(0x12, 0, 0, UIntPtr.Zero); keybd_event(0x12, 0, 2, UIntPtr.Zero); SetForegroundWindow(h); }
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint flags, int dx, int dy, uint data, UIntPtr extra);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }

    // PrintWindow with PW_CLIENTONLY | PW_RENDERFULLCONTENT: also captures the waterfall's composition surface.
    public static void SaveClient(IntPtr h, string path)
    {
        RECT r; GetClientRect(h, out r);
        int w = r.R - r.L, hh = r.B - r.T;
        using (var bmp = new Bitmap(w, hh, PixelFormat.Format32bppArgb))
        {
            using (var g = Graphics.FromImage(bmp))
            {
                IntPtr dc = g.GetHdc();
                PrintWindow(h, dc, 3);
                g.ReleaseHdc(dc);
            }
            bmp.Save(path, ImageFormat.Png);
        }
    }

    // Screen copy of the client area: needed for pop-ups (drop-downs, tool tips) that PrintWindow does not include.
    public static void SaveClientFromScreen(IntPtr h, string path)
    {
        RECT r; GetClientRect(h, out r);
        POINT p = new POINT { X = 0, Y = 0 }; ClientToScreen(h, ref p);
        int w = r.R - r.L, hh = r.B - r.T;
        using (var bmp = new Bitmap(w, hh, PixelFormat.Format32bppArgb))
        {
            using (var g = Graphics.FromImage(bmp)) g.CopyFromScreen(p.X, p.Y, 0, 0, new Size(w, hh));
            bmp.Save(path, ImageFormat.Png);
        }
    }

    public static void Crop(string path, int x, int y, int w, int h)
    {
        Bitmap src; using (var raw = new Bitmap(path)) src = new Bitmap(raw);
        w = Math.Min(w, src.Width - x); h = Math.Min(h, src.Height - y);
        using (var dst = src.Clone(new Rectangle(x, y, w, h), src.PixelFormat)) { src.Dispose(); dst.Save(path, ImageFormat.Png); }
    }

    public static void Click(int x, int y, bool dbl)
    {
        SetCursorPos(x, y);
        for (int i = 0; i < (dbl ? 2 : 1); i++)
        {
            mouse_event(2, 0, 0, 0, UIntPtr.Zero); mouse_event(4, 0, 0, 0, UIntPtr.Zero);
            System.Threading.Thread.Sleep(60);
        }
    }
}
'@
[void][Win]::SetProcessDPIAware()
$AE = [System.Windows.Automation.AutomationElement]
$script:App = $null
$script:Hwnd = [IntPtr]::Zero
$script:Root = $null

function Start-ZeeSdr([string[]]$ArgList, [int]$Width = 1500, [int]$Height = 960) {
    $env:ZEESDR_TEST_NO_AUDIO = '1'
    $env:ZEESDR_TEST_NO_RTLSDR = '1'
    $script:App = Start-Process -FilePath $script:Exe -ArgumentList $ArgList -PassThru
    $deadline = (Get-Date).AddSeconds(40)
    while ((Get-Date) -lt $deadline) {
        $script:App.Refresh()
        if ($script:App.MainWindowHandle -ne [IntPtr]::Zero) { break }
        Start-Sleep -Milliseconds 300
    }
    if ($script:App.MainWindowHandle -eq [IntPtr]::Zero) { throw 'ZeeSDR did not show a window' }
    $script:Hwnd = $script:App.MainWindowHandle
    [void][Win]::ShowWindow($script:Hwnd, 9)
    [void][Win]::MoveWindow($script:Hwnd, 40, 30, $Width, $Height, $true)
    [void][Win]::SetWindowPos($script:Hwnd, [IntPtr](-1), 40, 30, $Width, $Height, 0x40); [Win]::Focus($script:Hwnd)
    $script:Root = $AE::FromHandle($script:Hwnd)
    Start-Sleep -Seconds 2
    if (-not (Get-Section 'Radio') -and (Find-Ui 'SidePanelToggle' 2)) { Use-Ui (Find-Ui 'SidePanelToggle' 2) | Out-Null; Start-Sleep -Milliseconds 1200 }
}

function Stop-ZeeSdr {
    if ($script:App -and -not $script:App.HasExited) {
        [void]$script:App.CloseMainWindow()
        if (-not $script:App.WaitForExit(15000)) { $script:App.Kill() }
    }
    $script:App = $null
}

function Find-Ui([string]$Id, [int]$TimeoutSec = 6, [string]$Name = $null) {
    $cond = if ($Name) {
        New-Object System.Windows.Automation.PropertyCondition ($AE::NameProperty, $Name)
    } else {
        New-Object System.Windows.Automation.PropertyCondition ($AE::AutomationIdProperty, $Id)
    }
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    do {
        $e = $script:Root.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $cond)
        if ($e) { return $e }
        Start-Sleep -Milliseconds 250
    } while ((Get-Date) -lt $deadline)
    return $null
}

function Use-Ui($e) {
    if (-not $e) { return $false }
    foreach ($p in 'Invoke', 'Toggle', 'SelectionItem', 'ExpandCollapse') {
        $pat = $null
        $pattern = [System.Windows.Automation.AutomationPattern]::LookupById(0)
        switch ($p) {
            'Invoke' { $pattern = [System.Windows.Automation.InvokePattern]::Pattern }
            'Toggle' { $pattern = [System.Windows.Automation.TogglePattern]::Pattern }
            'SelectionItem' { $pattern = [System.Windows.Automation.SelectionItemPattern]::Pattern }
            'ExpandCollapse' { $pattern = [System.Windows.Automation.ExpandCollapsePattern]::Pattern }
        }
        if ($e.TryGetCurrentPattern($pattern, [ref]$pat)) {
            switch ($p) {
                'Invoke' { $pat.Invoke() }
                'Toggle' { $pat.Toggle() }
                'SelectionItem' { $pat.Select() }
                'ExpandCollapse' { if ($pat.Current.ExpandCollapseState -eq 'Collapsed') { $pat.Expand() } else { $pat.Collapse() } }
            }
            return $true
        }
    }
    return $false
}

function Click-Ui($e, [switch]$Double) {
    if (-not $e) { return }
    $r = $e.Current.BoundingRectangle
    [Win]::Click([int]($r.X + $r.Width / 2), [int]($r.Y + $r.Height / 2), [bool]$Double)
}

function Set-UiText($e, [string]$Text) {
    $pat = $null
    if ($e.TryGetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern, [ref]$pat)) { $pat.SetValue($Text); return $true }
    return $false
}

function Save-Shot([string]$Name, [switch]$FromScreen, [int]$Settle = 900, [int[]]$Crop = $null) {
    Start-Sleep -Milliseconds $Settle
    $path = Join-Path $script:OutDir "$Name.png"
    if ($FromScreen) { [Win]::SaveClientFromScreen($script:Hwnd, $path) } else { [Win]::SaveClient($script:Hwnd, $path) }
    if ($Crop) { [Win]::Crop($path, $Crop[0], $Crop[1], $Crop[2], $Crop[3]) }
    Write-Host "  shot $Name"
}

function Dump-Ui([int]$MaxDepth = 7) {
    $walker = [System.Windows.Automation.TreeWalker]::ControlViewWalker
    function Walk($el, $d) {
        if ($d -gt $MaxDepth) { return }
        $c = $walker.GetFirstChild($el)
        while ($c) {
            $id = $c.Current.AutomationId; $nm = $c.Current.Name; $ct = $c.Current.ControlType.ProgrammaticName -replace 'ControlType\.', ''
            if ($id -or $nm) { ('{0}{1} [{2}] id={3} name={4}' -f (' ' * $d), $ct, $c.Current.ClassName, $id, $nm) }
            Walk $c ($d + 1)
            $c = $walker.GetNextSibling($c)
        }
    }
    Walk $script:Root 0
}


function Find-All([string]$Name, [string]$ControlType = $null) {
    $cond = New-Object System.Windows.Automation.PropertyCondition ($AE::NameProperty, $Name)
    $found = $script:Root.FindAll([System.Windows.Automation.TreeScope]::Descendants, $cond)
    foreach ($x in $found) {
        if (-not $ControlType -or $x.Current.ControlType.ProgrammaticName -like "*$ControlType*") { $x }
    }
}

function Get-Section([string]$Name) {
    foreach ($x in (Find-All $Name 'Button')) { if ($x.Current.ClassName -like '*Expander*') { return $x } }
    foreach ($x in (Find-All $Name 'ListItem')) { return $x }
    return $null
}

function Open-Section([string]$Name) {
    $b = Get-Section $Name
    if (-not $b) {
        # the side panel may be hidden: show it and look again
        Use-Ui (Find-Ui 'SidePanelToggle' 2) | Out-Null
        Start-Sleep -Milliseconds 1200
        $b = Get-Section $Name
    }
    if (-not $b) { Write-Host "  (no section $Name)"; return $null }
    $pat = $null
    if ($b.TryGetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern, [ref]$pat)) {
        if ($pat.Current.ExpandCollapseState -eq 'Collapsed') { $pat.Expand() }
    } else { Use-Ui $b | Out-Null }
    Start-Sleep -Milliseconds 1200
    return $b
}

function Close-Section([string]$Name) {
    $b = Get-Section $Name
    if (-not $b) { return }
    $pat = $null
    if ($b.TryGetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern, [ref]$pat)) {
        if ($pat.Current.ExpandCollapseState -ne 'Collapsed') { $pat.Collapse() }
    }
    Start-Sleep -Milliseconds 500
}

# The control inside a setting row, for example Get-Setting 'Radio/noiseReduction' returns its combo box.
function Get-Setting([string]$Key, [string]$Type = $null) {
    $row = Find-Ui "Setting:$Key" 4
    if (-not $row) { return $null }
    $c = New-Object System.Windows.Automation.PropertyCondition ($AE::AutomationIdProperty, 'SettingControl')
    $all = $row.FindAll([System.Windows.Automation.TreeScope]::Descendants, $c)
    foreach ($x in $all) { if (-not $Type -or $x.Current.ControlType.ProgrammaticName -like "*$Type*") { return $x } }
    return $null
}

function Select-Option($combo, [string]$Option) {
    if (-not $combo) { return $false }
    $pat = $null
    if (-not $combo.TryGetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern, [ref]$pat)) { return $false }
    $pat.Expand(); Start-Sleep -Milliseconds 600
    $item = $null
    foreach ($x in (Find-All $Option 'ListItem')) { $item = $x; break }
    if (-not $item) { try { $pat.Collapse() } catch {}; Write-Host "  (no option $Option)"; return $false }
    $sp = $null
    if ($item.TryGetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern, [ref]$sp)) { $sp.Select() }
    Start-Sleep -Milliseconds 500
    try { $pat.Collapse() } catch {}
    return $true
}

function Set-Tier([string]$Tier) {
    Use-Ui (Find-Ui 'ToolbarOverflow') | Out-Null
    Start-Sleep -Milliseconds 600
    $id = if ($Tier -eq 'Advanced') { 'OverflowAdvanced' } else { 'OverflowSimple' }
    $mi = Find-Ui $id 3
    if ($mi) {
        $inv = $null
        if ($mi.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern, [ref]$inv)) { $inv.Invoke() } else { Use-Ui $mi | Out-Null }
    }
    Start-Sleep -Milliseconds 900
}

function Send-Keys([string]$Keys) { [System.Windows.Forms.SendKeys]::SendWait($Keys); Start-Sleep -Milliseconds 400 }

function Step([string]$Name, [scriptblock]$Body) {
    try { & $Body } catch { Write-Host "  !! $Name failed: $($_.Exception.Message)" }
}

# Closes the open dialog by its Close button (the title bar's own Close button has the id "Close").
function Close-Dialog {
    foreach ($x in (Find-All 'Close' 'Button')) { if ($x.Current.AutomationId -ne 'Close') { Use-Ui $x | Out-Null; Start-Sleep -Milliseconds 600; return } }
    Send-Keys '{ESC}'
}

# Scrolls an element (found by AutomationId) into view in the side panel.
function Scroll-To([string]$Id) {
    $e = Find-Ui $Id 3
    if (-not $e) { return }
    $pat = $null
    if ($e.TryGetCurrentPattern([System.Windows.Automation.ScrollItemPattern]::Pattern, [ref]$pat)) { $pat.ScrollIntoView() }
    Start-Sleep -Milliseconds 700
}

# Gives the window the keyboard focus (a click on the empty title bar) and presses Escape: closes flyouts, menus, the
# command palette and dialogs without touching anything else.
function Dismiss {
    $r = New-Object Win+RECT
    [void][Win]::GetWindowRect($script:Hwnd, [ref]$r)
    [Win]::Click(($r.L + 1650), ($r.T + 38), $false)
    Start-Sleep -Milliseconds 300
    Send-Keys '{ESC}'
    Start-Sleep -Milliseconds 500
}


