# SPDX-License-Identifier: GPL-3.0-or-later
# Writes a synthetic I/Q recording for the README screenshots: five made-up FM "stations" and two steady carriers around
# 98 MHz, plus noise. Nothing in it is a real broadcast. The File source reads the centre frequency from the name.
#   scripts/make-demo-iq.ps1 -Out <dir>\demo_98000000Hz.wav [-Seconds 8]
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Out,
    [double]$Seconds = 8,
    # fm (default): five made-up FM stations around 98 MHz. vor: one made-up VOR beacon 10 kHz above the centre, on the
    # given radial, for the airport-beacon compass (the file is 50 kS/s, so name it vor_113000000Hz.wav).
    [ValidateSet('fm', 'vor')][string]$Kind = 'fm',
    [double]$Radial = 135
)
$ErrorActionPreference = 'Stop'
if ((Split-Path -Leaf $Out) -notmatch '\d+Hz') { throw 'the file name must contain <centre>Hz, e.g. demo_98000000Hz.wav' }
Add-Type -Language CSharp -TypeDefinition @'
using System;
using System.IO;
public static class DemoIq
{
    static void Header(BinaryWriter w, int fs, long n)
    {
        long bytes = n * 4;
        w.Write(new[] { 'R', 'I', 'F', 'F' }); w.Write((uint)(36 + bytes)); w.Write(new[] { 'W', 'A', 'V', 'E' });
        w.Write(new[] { 'f', 'm', 't', ' ' }); w.Write((uint)16); w.Write((ushort)1); w.Write((ushort)2);
        w.Write((uint)fs); w.Write((uint)(fs * 4)); w.Write((ushort)4); w.Write((ushort)16);
        w.Write(new[] { 'd', 'a', 't', 'a' }); w.Write((uint)bytes);
    }

    // The same construction as the engine test: 30 Hz variable (AM) and a 9960 Hz reference (FM, 480 Hz deviation).
    public static void WriteVor(string path, double radialDeg, double seconds)
    {
        const int fs = 50000;
        long n = (long)(fs * seconds);
        double twoPi = 2 * Math.PI, radial = radialDeg * twoPi / 360.0;
        var rng = new Random(3);
        using (var f = new FileStream(path, FileMode.Create))
        using (var w = new BinaryWriter(f))
        {
            Header(w, fs, n);
            for (long k = 0; k < n; k++)
            {
                double t = (double)k / fs;
                double variable = Math.Cos(twoPi * 30 * t - radial);
                double reference = Math.Cos(twoPi * 9960 * t + (480.0 / 30.0) * Math.Sin(twoPi * 30 * t));
                double env = 0.3 * (1.0 + 0.3 * variable + 0.3 * reference);
                double u1 = 1.0 - rng.NextDouble(), u2 = rng.NextDouble(), g = Math.Sqrt(-2 * Math.Log(u1));
                double i = env * Math.Cos(twoPi * 10000 * t) + 0.004 * g * Math.Cos(twoPi * u2);
                double q = env * Math.Sin(twoPi * 10000 * t) + 0.004 * g * Math.Sin(twoPi * u2);
                w.Write((short)Math.Round(Math.Max(-1, Math.Min(1, i)) * 32767));
                w.Write((short)Math.Round(Math.Max(-1, Math.Min(1, q)) * 32767));
            }
        }
    }

    public static void Write(string path, int fs, double seconds)
    {
        long n = (long)(fs * seconds);
        var rng = new Random(7);
        double[] off = { -800000, -350000, 100000, 550000, -100000 };
        double[] dev = { 60000, 60000, 60000, 60000, 4000 };
        double[] amp = { 0.22, 0.30, 0.26, 0.16, 0.12 };
        bool[] pilot = { false, false, false, false, false };
        double[] f0 = { 330, 520, 410, 700, 600 };
        double[] ph = new double[5];
        double[] ap = new double[5];
        using (var f = new FileStream(path, FileMode.Create))
        using (var w = new BinaryWriter(f))
        {
            long bytes = n * 4;
            w.Write(new[] { 'R', 'I', 'F', 'F' }); w.Write((uint)(36 + bytes)); w.Write(new[] { 'W', 'A', 'V', 'E' });
            w.Write(new[] { 'f', 'm', 't', ' ' }); w.Write((uint)16); w.Write((ushort)1); w.Write((ushort)2);
            w.Write((uint)fs); w.Write((uint)(fs * 4)); w.Write((ushort)4); w.Write((ushort)16);
            w.Write(new[] { 'd', 'a', 't', 'a' }); w.Write((uint)bytes);
            for (long k = 0; k < n; k++)
            {
                double t = (double)k / fs, i = 0, q = 0;
                for (int s = 0; s < 5; s++)
                {
                    double env = 0.5 + 0.5 * Math.Sin(2 * Math.PI * (0.7 + 0.13 * s) * t);
                    double fm = f0[s] * (1 + 2.5 * (0.5 + 0.5 * Math.Sin(2 * Math.PI * (0.31 + 0.07 * s) * t)));
                    ap[s] = (ap[s] + 2 * Math.PI * fm / fs) % (2 * Math.PI * 1000);
                    double a = 0.55 * env * Math.Sin(ap[s]) + 0.25 * Math.Sin(ap[s] * 1.51);
                    if (pilot[s]) a = 0.8 * a + 0.09 * Math.Sin(2 * Math.PI * 19000 * t) + 0.15 * Math.Sin(2 * Math.PI * 38000 * t) * Math.Sin(ap[s] * 0.5);
                    ph[s] = (ph[s] + 2 * Math.PI * (off[s] + dev[s] * a) / fs) % (2 * Math.PI);
                    i += amp[s] * Math.Cos(ph[s]); q += amp[s] * Math.Sin(ph[s]);
                }
                i += 0.05 * Math.Cos(2 * Math.PI * 300000 * t); q += 0.05 * Math.Sin(2 * Math.PI * 300000 * t);
                i += 0.04 * Math.Cos(-2 * Math.PI * 600000 * t); q += 0.04 * Math.Sin(-2 * Math.PI * 600000 * t);
                double u1 = 1.0 - rng.NextDouble(), u2 = rng.NextDouble(), g = Math.Sqrt(-2 * Math.Log(u1));
                i += 0.012 * g * Math.Cos(2 * Math.PI * u2); q += 0.012 * g * Math.Sin(2 * Math.PI * u2);
                w.Write((short)Math.Round(Math.Max(-1, Math.Min(1, i)) * 32767));
                w.Write((short)Math.Round(Math.Max(-1, Math.Min(1, q)) * 32767));
            }
        }
    }
}
'@
if ($Kind -eq 'vor') { [DemoIq]::WriteVor([IO.Path]::GetFullPath($Out), $Radial, $Seconds) }
else { [DemoIq]::Write([IO.Path]::GetFullPath($Out), 2048000, $Seconds) }
"wrote $Out"


