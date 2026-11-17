// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers.Binary;
using System.Text.RegularExpressions;

namespace ZeeSDR.Tests.Shared;

/// <summary>
/// Writes a test I/Q recording for the engine's File source: a 16-bit stereo (I, Q) PCM WAV holding one carrier tone
/// plus seeded Gaussian noise. The File source reads the centre frequency from the file name, so the name must contain
/// <c>&lt;centre&gt;Hz</c> (for example <c>test_100000000Hz.wav</c>); the sample rate comes from the WAV header.
/// </summary>
internal static partial class IqWavWriter
{
    /// <param name="path">Target file; its name must contain digits followed by "Hz".</param>
    /// <param name="sampleRate">Samples per second (complex).</param>
    /// <param name="seconds">Length of the recording.</param>
    /// <param name="toneOffsetHz">Offset of the carrier from the centre frequency.</param>
    /// <param name="amplitude">Carrier amplitude, full scale = 1.</param>
    /// <param name="noiseSigma">Standard deviation of the noise, per I/Q component, full scale = 1.</param>
    /// <param name="seed">Seed of the noise generator: the same arguments always give the same file.</param>
    public static void Write(string path, int sampleRate, double seconds, double toneOffsetHz, float amplitude,
        float noiseSigma, int seed)
    {
        ArgumentNullException.ThrowIfNull(path);
        ArgumentOutOfRangeException.ThrowIfNegativeOrZero(sampleRate);
        ArgumentOutOfRangeException.ThrowIfNegativeOrZero(seconds);
        if (!CentreInName().IsMatch(Path.GetFileName(path)))
        {
            throw new ArgumentException("the file name must contain <centre>Hz, e.g. test_100000000Hz.wav", nameof(path));
        }

        long samples = (long)Math.Round(sampleRate * seconds);
        const int BlockAlign = 4; // 2 channels x 16 bit
        long dataBytes = samples * BlockAlign;
        if (dataBytes > uint.MaxValue - 36)
        {
            throw new ArgumentOutOfRangeException(nameof(seconds), "the recording would exceed 4 GB");
        }

        var rng = new Random(seed);
        double phaseStep = 2 * Math.PI * toneOffsetHz / sampleRate;
        using var file = new FileStream(path, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 16);
        Span<byte> header = stackalloc byte[44];
        "RIFF"u8.CopyTo(header);
        BinaryPrimitives.WriteUInt32LittleEndian(header[4..], (uint)(36 + dataBytes));
        "WAVE"u8.CopyTo(header[8..]);
        "fmt "u8.CopyTo(header[12..]);
        BinaryPrimitives.WriteUInt32LittleEndian(header[16..], 16);
        BinaryPrimitives.WriteUInt16LittleEndian(header[20..], 1); // PCM
        BinaryPrimitives.WriteUInt16LittleEndian(header[22..], 2);
        BinaryPrimitives.WriteUInt32LittleEndian(header[24..], (uint)sampleRate);
        BinaryPrimitives.WriteUInt32LittleEndian(header[28..], (uint)(sampleRate * BlockAlign));
        BinaryPrimitives.WriteUInt16LittleEndian(header[32..], BlockAlign);
        BinaryPrimitives.WriteUInt16LittleEndian(header[34..], 16);
        "data"u8.CopyTo(header[36..]);
        BinaryPrimitives.WriteUInt32LittleEndian(header[40..], (uint)dataBytes);
        file.Write(header);

        byte[] chunk = new byte[BlockAlign * 8192];
        int used = 0;
        for (long n = 0; n < samples; n++)
        {
            double phase = phaseStep * n % (2 * Math.PI);
            double i = amplitude * Math.Cos(phase) + noiseSigma * Gaussian(rng);
            double q = amplitude * Math.Sin(phase) + noiseSigma * Gaussian(rng);
            BinaryPrimitives.WriteInt16LittleEndian(chunk.AsSpan(used), ToPcm(i));
            BinaryPrimitives.WriteInt16LittleEndian(chunk.AsSpan(used + 2), ToPcm(q));
            used += BlockAlign;
            if (used == chunk.Length)
            {
                file.Write(chunk, 0, used);
                used = 0;
            }
        }

        file.Write(chunk, 0, used);
    }

    private static short ToPcm(double x) => (short)Math.Round(Math.Clamp(x, -1.0, 1.0) * 32767.0);

    // Box-Muller: one standard normal value per call.
    private static double Gaussian(Random rng)
    {
        double u1 = 1.0 - rng.NextDouble(); // (0, 1]: never log(0)
        double u2 = rng.NextDouble();
        return Math.Sqrt(-2.0 * Math.Log(u1)) * Math.Cos(2 * Math.PI * u2);
    }

    [GeneratedRegex("[0-9]+Hz")]
    private static partial Regex CentreInName();
}
