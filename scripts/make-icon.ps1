# SPDX-License-Identifier: GPL-3.0-or-later
# Regenerates assets/brand/zeesdr.ico (16-256 px) from the SVG masters. The ICO is committed, so builds and CI never
# run this; rerun it only after changing the SVGs.
#   scripts/make-icon.ps1
# 16/20/24 px come from zeesdr-glyph-small.svg (the simplified small-size glyph), 32-256 px from zeesdr-icon.svg.
# The SVGs are rasterized by headless Microsoft Edge (already on every Windows 11 machine), downscaled with
# System.Drawing, and written as a multi-size ICO.
[CmdletBinding()]
param(
    [string]$Out
)
$ErrorActionPreference = 'Stop'
# $PSScriptRoot is empty in param defaults under Windows PowerShell 5.1, so the default is set here.
$brand = Join-Path (Split-Path -Parent $PSScriptRoot) 'assets\brand'
if (-not $Out) { $Out = Join-Path $brand 'zeesdr.ico' }
$Out = [IO.Path]::GetFullPath($Out)
$edge = @("${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe",
    "$env:ProgramFiles\Microsoft\Edge\Application\msedge.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $edge) { throw 'Microsoft Edge (msedge.exe) not found in Program Files' }
Add-Type -AssemblyName System.Drawing

$work = Join-Path ([IO.Path]::GetTempPath()) ("zeesdr-icon-" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force $work | Out-Null

function ConvertTo-Png([string]$svg, [int]$px) {
    $png = Join-Path $work ([IO.Path]::GetFileNameWithoutExtension($svg) + "-$px.png")
    $html = Join-Path $work 'wrap.html'
    $src = 'file:///' + $svg.Replace('\', '/')
    Set-Content $html "<html><body style=`"margin:0;background:transparent`"><img src=`"$src`" width=`"$px`" height=`"$px`" style=`"display:block`"></body></html>" -Encoding utf8
    $edgeArgs = @('--headless', '--disable-gpu', '--hide-scrollbars', '--default-background-color=00000000',
        "--user-data-dir=$work\profile", "--screenshot=$png", "--window-size=$px,$px", ('file:///' + $html.Replace('\', '/')))
    $p = Start-Process $edge -ArgumentList $edgeArgs -PassThru -Wait -WindowStyle Hidden
    if ($p.ExitCode -ne 0 -or -not (Test-Path $png)) { throw "Edge failed to render $svg ($($p.ExitCode))" }
    return $png
}

# Halves the image until one more halving would pass the target, then does the last step: a cleaner small icon
# than one big bicubic jump.
function Get-Scaled([System.Drawing.Bitmap]$src, [int]$px) {
    $cur = $src
    while ($cur.Width / 2 -ge $px) { $cur = Resize $cur ([int]($cur.Width / 2)) }
    if ($cur.Width -ne $px) { $cur = Resize $cur $px }
    return $cur
}
function Resize([System.Drawing.Bitmap]$b, [int]$px) {
    $r = New-Object System.Drawing.Bitmap($px, $px, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($r)
    $g.CompositingMode = [System.Drawing.Drawing2D.CompositingMode]::SourceCopy
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
    $attr = New-Object System.Drawing.Imaging.ImageAttributes
    $attr.SetWrapMode([System.Drawing.Drawing2D.WrapMode]::TileFlipXY)
    $g.DrawImage($b, (New-Object System.Drawing.Rectangle(0, 0, $px, $px)), 0, 0, $b.Width, $b.Height, [System.Drawing.GraphicsUnit]::Pixel, $attr)
    $g.Dispose()
    return $r
}

# 256 px is stored as PNG; smaller sizes as classic 32-bit DIBs (BITMAPINFOHEADER, bottom-up BGRA, empty AND mask),
# which every icon reader handles (GDI+ mis-decodes small PNG frames).
function Get-IconEntry([System.Drawing.Bitmap]$bmp) {
    $ms = New-Object IO.MemoryStream
    if ($bmp.Width -ge 256) {
        $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
        return $ms.ToArray()
    }
    $n = $bmp.Width
    $rect = New-Object System.Drawing.Rectangle(0, 0, $n, $n)
    $data = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $pixels = New-Object byte[] ($data.Stride * $n)
    [Runtime.InteropServices.Marshal]::Copy($data.Scan0, $pixels, 0, $pixels.Length)
    $bmp.UnlockBits($data)
    $maskStride = [int]([Math]::Ceiling($n / 32.0) * 4)
    $w = New-Object IO.BinaryWriter($ms)
    $w.Write([uint32]40); $w.Write([int32]$n); $w.Write([int32]($n * 2)); $w.Write([uint16]1); $w.Write([uint16]32)
    $w.Write([uint32]0); $w.Write([uint32](($n * 4 + $maskStride) * $n)); $w.Write([int32]0); $w.Write([int32]0)
    $w.Write([uint32]0); $w.Write([uint32]0)
    for ($y = $n - 1; $y -ge 0; $y--) { $w.Write($pixels, $y * $data.Stride, $n * 4) }
    $w.Write((New-Object byte[] ($maskStride * $n)))
    $w.Flush()
    return $ms.ToArray()
}

try {
    $big = [System.Drawing.Bitmap]::FromFile((ConvertTo-Png (Join-Path $brand 'zeesdr-icon.svg') 1024))
    $small = [System.Drawing.Bitmap]::FromFile((ConvertTo-Png (Join-Path $brand 'zeesdr-glyph-small.svg') 256))
    $sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
    $images = foreach ($s in $sizes) {
        $bmp = if ($s -le 24) { Get-Scaled $small $s } else { Get-Scaled $big $s }
        , @($s, (Get-IconEntry $bmp))
    }

    # ICONDIR + one ICONDIRENTRY per image, then the PNG payloads.
    $fs = [IO.File]::Create($Out)
    $w = New-Object IO.BinaryWriter($fs)
    $w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$images.Count)
    $offset = 6 + 16 * $images.Count
    foreach ($img in $images) {
        $dim = if ($img[0] -ge 256) { 0 } else { $img[0] }
        $w.Write([byte]$dim); $w.Write([byte]$dim); $w.Write([byte]0); $w.Write([byte]0)
        $w.Write([uint16]1); $w.Write([uint16]32)
        $w.Write([uint32]$img[1].Length); $w.Write([uint32]$offset)
        $offset += $img[1].Length
    }
    foreach ($img in $images) { $w.Write([byte[]]$img[1]) }
    $w.Dispose()
    $big.Dispose(); $small.Dispose()
    Write-Host "wrote $Out ($($sizes -join ', ') px)"
}
finally {
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
