# SPDX-License-Identifier: GPL-3.0-or-later
# Builds docs/images/hero.png: a banner made of three real screenshots from docs/images (nothing is drawn or mocked up)
# beside the product name and tagline. Run it after scripts/capture-readme-screens.ps1 and scripts/optimize-png.ps1.
#   scripts/make-readme-hero.ps1 [-Images docs/images]
[CmdletBinding()]
param([string]$Images = (Join-Path (Split-Path -Parent $PSScriptRoot) 'docs\images'))
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$W = 1600; $H = 700
$bmp = New-Object System.Drawing.Bitmap $W, $H
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = 'HighQuality'; $g.InterpolationMode = 'HighQualityBicubic'; $g.TextRenderingHint = 'AntiAlias'
$rect = New-Object System.Drawing.Rectangle 0, 0, $W, $H
$grad = New-Object System.Drawing.Drawing2D.LinearGradientBrush $rect, ([System.Drawing.Color]::FromArgb(11, 18, 32)), ([System.Drawing.Color]::FromArgb(20, 40, 70)), 20.0
$g.FillRectangle($grad, $rect)

function Draw-Shot([string]$Name, [int]$X, [int]$Y, [int]$Width) {
    $img = [System.Drawing.Image]::FromFile((Join-Path $Images $Name))
    $h = [int]($img.Height * $Width / $img.Width)
    $shadow = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(110, 0, 0, 0))
    $g.FillRectangle($shadow, ($X + 8), ($Y + 10), $Width, $h)
    $g.DrawImage($img, $X, $Y, $Width, $h)
    $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(90, 148, 163, 184)), 1
    $g.DrawRectangle($pen, $X, $Y, $Width, $h)
    $img.Dispose()
}
Draw-Shot 'main-window.png' 470 50 640
Draw-Shot 'find-stations.png' 1000 80 560
Draw-Shot 'signal-finder.png' 800 300 700

$white = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(241, 245, 249))
$cyan = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(125, 211, 252))
$grey = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(148, 163, 184))
$f1 = New-Object System.Drawing.Font 'Segoe UI Semibold', 78, ([System.Drawing.FontStyle]::Regular), ([System.Drawing.GraphicsUnit]::Pixel)
$f2 = New-Object System.Drawing.Font 'Segoe UI', 30, ([System.Drawing.FontStyle]::Regular), ([System.Drawing.GraphicsUnit]::Pixel)
$f3 = New-Object System.Drawing.Font 'Segoe UI', 22, ([System.Drawing.FontStyle]::Regular), ([System.Drawing.GraphicsUnit]::Pixel)
$g.DrawString('ZeeSDR', $f1, $white, 50, 120)
$g.DrawString('Software-defined radio', $f2, $cyan, 56, 232)
$g.DrawString('that explains itself.', $f2, $cyan, 56, 272)
$g.DrawString('Native Windows. GPU waterfall.', $f3, $grey, 58, 350)
$g.DrawString('Built on SDR++.', $f3, $grey, 58, 382)
$g.Dispose()
$out = Join-Path $Images 'hero.png'
$bmp.Save($out, [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()
"wrote $out"


