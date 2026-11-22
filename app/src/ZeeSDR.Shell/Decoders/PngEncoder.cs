// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers.Binary;
using System.IO.Compression;

namespace ZeeSDR.Shell.Decoders;

/// <summary>
/// A small PNG writer for decoder pictures (8-bit grey or 8-bit RGB, no interlace, filter 0). It uses only the framework's
/// zlib stream, so no package is needed. Pure and thread-safe: callers run it on the thread pool.
/// </summary>
public static class PngEncoder
{
    private static readonly byte[] Signature = [0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A];
    private static readonly uint[] Crc = BuildCrcTable();

    /// <summary>The PNG bytes of <paramref name="rows"/> rows of <paramref name="width"/> pixels; <paramref name="pixels"/> holds at least that many bytes.</summary>
    public static byte[] Encode(ReadOnlySpan<byte> pixels, int width, int rows, PixelFormat format)
    {
        int bpp = format == PixelFormat.Rgb8 ? 3 : 1;
        if (width <= 0 || rows <= 0 || (long)width * rows * bpp > pixels.Length)
        {
            throw new ArgumentOutOfRangeException(nameof(pixels), "The pixel data does not match the size.");
        }

        using var raw = new MemoryStream();
        using (var z = new ZLibStream(raw, CompressionLevel.Fastest, leaveOpen: true))
        {
            int stride = width * bpp;
            z.WriteByte(0);
            for (int y = 0; y < rows; y++)
            {
                if (y > 0)
                {
                    z.WriteByte(0); // filter: none
                }

                z.Write(pixels.Slice(y * stride, stride));
            }
        }

        using var png = new MemoryStream();
        png.Write(Signature);
        Span<byte> ihdr = stackalloc byte[13];
        BinaryPrimitives.WriteUInt32BigEndian(ihdr, (uint)width);
        BinaryPrimitives.WriteUInt32BigEndian(ihdr[4..], (uint)rows);
        ihdr[8] = 8; // bit depth
        ihdr[9] = (byte)(format == PixelFormat.Rgb8 ? 2 : 0); // colour type
        ihdr[10] = 0;
        ihdr[11] = 0;
        ihdr[12] = 0;
        Chunk(png, "IHDR"u8, ihdr);
        Chunk(png, "IDAT"u8, raw.ToArray());
        Chunk(png, "IEND"u8, []);
        return png.ToArray();
    }

    /// <summary>A copy of the picture turned half a turn (the last pixel first); the satellite passes that arrive upside down.</summary>
    public static byte[] Rotate180(ReadOnlySpan<byte> pixels, int width, int rows, int bytesPerPixel)
    {
        int total = checked(width * rows);
        var o = new byte[total * bytesPerPixel];
        for (int i = 0; i < total; i++)
        {
            pixels.Slice(i * bytesPerPixel, bytesPerPixel).CopyTo(o.AsSpan((total - 1 - i) * bytesPerPixel, bytesPerPixel));
        }

        return o;
    }

    private static void Chunk(Stream s, ReadOnlySpan<byte> type, ReadOnlySpan<byte> data)
    {
        Span<byte> n = stackalloc byte[4];
        BinaryPrimitives.WriteUInt32BigEndian(n, (uint)data.Length);
        s.Write(n);
        s.Write(type);
        s.Write(data);
        uint c = 0xFFFFFFFF;
        foreach (byte b in type)
        {
            c = Crc[(c ^ b) & 0xFF] ^ (c >> 8);
        }

        foreach (byte b in data)
        {
            c = Crc[(c ^ b) & 0xFF] ^ (c >> 8);
        }

        BinaryPrimitives.WriteUInt32BigEndian(n, c ^ 0xFFFFFFFF);
        s.Write(n);
    }

    private static uint[] BuildCrcTable()
    {
        var t = new uint[256];
        for (uint n = 0; n < 256; n++)
        {
            uint c = n;
            for (int k = 0; k < 8; k++)
            {
                c = (c & 1) != 0 ? 0xEDB88320 ^ (c >> 1) : c >> 1;
            }

            t[n] = c;
        }

        return t;
    }
}
