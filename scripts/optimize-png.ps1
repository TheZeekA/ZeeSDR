# SPDX-License-Identifier: GPL-3.0-or-later
# Shrinks PNG screenshots to 256-colour indexed PNGs (median cut over 5-bit colour, no dithering) so docs/images stay small.
#   scripts/optimize-png.ps1 -Path docs/images/*.png [-MaxWidth 1400]
# The pictures are interface screenshots, so 256 colours lose almost nothing visible. Files are rewritten in place.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string[]]$Path,
    [int]$MaxWidth = 0
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -Language CSharp -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.Linq;

public static class PngQuant
{
    sealed class Box { public List<int> Bins = new List<int>(); public long Count; }

    public static void Run(string src, string dst, int maxWidth)
    {
        Bitmap srcBmp;
        using (var raw = new Bitmap(src))
        {
            int w = raw.Width, h = raw.Height;
            if (maxWidth > 0 && w > maxWidth) { h = (int)Math.Round(h * (double)maxWidth / w); w = maxWidth; }
            srcBmp = new Bitmap(w, h, PixelFormat.Format32bppArgb);
            using (var g = Graphics.FromImage(srcBmp))
            {
                g.InterpolationMode = System.Drawing.Drawing2D.InterpolationMode.HighQualityBicubic;
                g.PixelOffsetMode = System.Drawing.Drawing2D.PixelOffsetMode.HighQuality;
                g.DrawImage(raw, 0, 0, w, h);
            }
        }
        int W = srcBmp.Width, H = srcBmp.Height;
        var data = srcBmp.LockBits(new Rectangle(0, 0, W, H), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        byte[] px = new byte[data.Stride * H];
        System.Runtime.InteropServices.Marshal.Copy(data.Scan0, px, 0, px.Length);
        int stride = data.Stride;
        srcBmp.UnlockBits(data);

        long[] hist = new long[32768];
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
            {
                int o = y * stride + x * 4;
                hist[((px[o + 2] >> 3) << 10) | ((px[o + 1] >> 3) << 5) | (px[o] >> 3)]++;
            }
        var first = new Box();
        for (int i = 0; i < 32768; i++) if (hist[i] > 0) { first.Bins.Add(i); first.Count += hist[i]; }
        var boxes = new List<Box> { first };
        while (boxes.Count < 256)
        {
            Box best = boxes.Where(b => b.Bins.Count > 1).OrderByDescending(b => b.Count).FirstOrDefault();
            if (best == null) break;
            int[] mn = { 31, 31, 31 }, mx = { 0, 0, 0 };
            foreach (int b in best.Bins)
            {
                int[] c = { (b >> 10) & 31, (b >> 5) & 31, b & 31 };
                for (int k = 0; k < 3; k++) { mn[k] = Math.Min(mn[k], c[k]); mx[k] = Math.Max(mx[k], c[k]); }
            }
            int axis = 0; int rng = mx[0] - mn[0];
            for (int k = 1; k < 3; k++) if (mx[k] - mn[k] > rng) { rng = mx[k] - mn[k]; axis = k; }
            int shift = axis == 0 ? 10 : axis == 1 ? 5 : 0;
            var sorted = best.Bins.OrderBy(b => (b >> shift) & 31).ToList();
            long half = best.Count / 2, acc = 0; int cut = 0;
            for (; cut < sorted.Count - 2; cut++) { acc += hist[sorted[cut]]; if (acc >= half) break; }
            var a = new Box(); var bb = new Box();
            for (int i = 0; i < sorted.Count; i++) { var t = i <= cut ? a : bb; t.Bins.Add(sorted[i]); t.Count += hist[sorted[i]]; }
            boxes.Remove(best); boxes.Add(a); boxes.Add(bb);
        }
        int[] map = new int[32768];
        var pal = new Color[256];
        for (int i = 0; i < boxes.Count; i++)
        {
            double r = 0, g = 0, b = 0;
            foreach (int bin in boxes[i].Bins) { double c = hist[bin]; r += c * ((bin >> 10) & 31); g += c * ((bin >> 5) & 31); b += c * (bin & 31); }
            double n = boxes[i].Count;
            pal[i] = Color.FromArgb((int)Math.Round(r / n * 8 + 4), (int)Math.Round(g / n * 8 + 4), (int)Math.Round(b / n * 8 + 4));
            foreach (int bin in boxes[i].Bins) map[bin] = i;
        }
        var outBmp = new Bitmap(W, H, PixelFormat.Format8bppIndexed);
        var cp = outBmp.Palette;
        for (int i = 0; i < 256; i++) cp.Entries[i] = i < boxes.Count ? pal[i] : Color.Black;
        outBmp.Palette = cp;
        var od = outBmp.LockBits(new Rectangle(0, 0, W, H), ImageLockMode.WriteOnly, PixelFormat.Format8bppIndexed);
        byte[] ob = new byte[od.Stride * H];
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
            {
                int o = y * stride + x * 4;
                ob[y * od.Stride + x] = (byte)map[((px[o + 2] >> 3) << 10) | ((px[o + 1] >> 3) << 5) | (px[o] >> 3)];
            }
        System.Runtime.InteropServices.Marshal.Copy(ob, 0, od.Scan0, ob.Length);
        outBmp.UnlockBits(od);
        outBmp.Save(dst, ImageFormat.Png);
        outBmp.Dispose(); srcBmp.Dispose();
    }
}
'@
foreach ($p in $Path) {
    foreach ($f in (Resolve-Path $p)) {
        $tmp = "$($f.Path).tmp.png"
        $before = (Get-Item $f.Path).Length
        [PngQuant]::Run($f.Path, $tmp, $MaxWidth)
        Move-Item -Force $tmp $f.Path
        '{0}: {1:N0} KB -> {2:N0} KB' -f (Split-Path -Leaf $f.Path), ($before / 1KB), ((Get-Item $f.Path).Length / 1KB)
    }
}

