// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers.Binary;

namespace ZeeSDR.Shell.Recording;

/// <summary>What a WAV header says: sample rate, channels, bits per sample, the data's size in bytes and whether it is IEEE float.</summary>
public sealed record WavInfo(int Rate, int Channels, int Bits, long DataBytes, bool IsFloat)
{
    /// <summary>How long the data plays.</summary>
    public TimeSpan Length => TimeSpan.FromSeconds((double)DataBytes / ((long)Rate * Channels * Math.Max(1, Bits / 8)));
}

/// <summary>
/// Reads a WAV file's header (untrusted: the recordings folder can hold anything). Only the first 64 KiB are read. The
/// RIFF and data sizes may be stale or false: the recorder rewrites them every 2 s while it writes (ruling I1), so a
/// data size of 0, or one past the end of the file, means "to the end of the file".
/// </summary>
public static class WavHeader
{
    /// <summary>The most bytes of a file read to find the header.</summary>
    public const int MaxHeaderBytes = 64 * 1024;

    private const ushort FormatPcm = 1;
    private const ushort FormatFloat = 3;
    private const ushort FormatExtensible = 0xFFFE;

    /// <summary>The header, or null when it isn't a PCM or float WAV header this can read.</summary>
    public static WavInfo? Read(Stream s)
    {
        ArgumentNullException.ThrowIfNull(s);
        byte[] head = new byte[MaxHeaderBytes];
        int n = 0;
        int got;
        while (n < head.Length && (got = s.Read(head, n, head.Length - n)) > 0)
        {
            n += got;
        }

        // A stream that can't seek has a known length only when it ended inside the part read; otherwise the size is
        // taken as written (a 0 then means what was read).
        long fileLength = s.CanSeek ? s.Length : n < head.Length ? n : long.MaxValue;
        ReadOnlySpan<byte> b = head.AsSpan(0, n);
        if (b.Length < 12 || !b[..4].SequenceEqual("RIFF"u8) || !b.Slice(8, 4).SequenceEqual("WAVE"u8))
        {
            return null;
        }

        int pos = 12;
        (ushort Format, int Channels, int Rate, int Bits)? fmt = null;
        while (pos + 8 <= b.Length)
        {
            ReadOnlySpan<byte> id = b.Slice(pos, 4);
            uint size = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(pos + 4, 4));
            int body = pos + 8;
            if (id.SequenceEqual("fmt "u8))
            {
                if (size < 16 || body + 16 > b.Length)
                {
                    return null;
                }

                ushort format = BinaryPrimitives.ReadUInt16LittleEndian(b.Slice(body, 2));
                if (format == FormatExtensible && size >= 26 && body + 26 <= b.Length)
                {
                    format = BinaryPrimitives.ReadUInt16LittleEndian(b.Slice(body + 24, 2)); // the sub-format GUID's first two bytes
                }

                fmt = (format, BinaryPrimitives.ReadUInt16LittleEndian(b.Slice(body + 2, 2)), (int)BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(body + 4, 4)),
                    BinaryPrimitives.ReadUInt16LittleEndian(b.Slice(body + 14, 2)));
            }
            else if (id.SequenceEqual("data"u8))
            {
                if (fmt is not { } f || f.Format is not (FormatPcm or FormatFloat) || f.Channels is < 1 or > 32 || f.Rate is <= 0 or > 100_000_000
                    || f.Bits is not (8 or 16 or 24 or 32 or 64))
                {
                    return null;
                }

                long toEnd = Math.Max(0, fileLength == long.MaxValue ? n - body : fileLength - body);
                long data = size == 0 || (fileLength != long.MaxValue && size > toEnd) ? toEnd : size; // ruling I1
                return new WavInfo(f.Rate, f.Channels, f.Bits, data, f.Format == FormatFloat);
            }

            long next = (long)body + size + (size & 1); // chunks are word-aligned
            if (next > b.Length)
            {
                return null; // the data chunk would be past the part read: not a header this reads
            }

            pos = (int)next;
        }

        return null;
    }
}
