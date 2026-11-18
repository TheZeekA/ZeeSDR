// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using System.Runtime.InteropServices;
using Windows.Graphics.Imaging;
using Windows.Storage.Streams;

namespace ZeeSDR.App.SelfTest;

/// <summary>
/// Captures a window's client area to a PNG (the self-test's <c>--screenshot</c>). It uses
/// <c>PrintWindow(PW_CLIENTONLY | PW_RENDERFULLCONTENT)</c>, which also captures the composition content (the waterfall's
/// swap chain) and works in a locked session (spike pitfall 6). Call <see cref="SavePngAsync"/> off the window's UI
/// thread: <c>PrintWindow</c> sends the window a message, which the UI thread must be free to handle.
/// </summary>
internal static class WindowCapture
{
    private const uint PwClientOnly = 0x1;
    private const uint PwRenderFullContent = 0x2;

    /// <summary>Saves the client area of <paramref name="hwnd"/> to <paramref name="path"/> and returns its size in pixels.</summary>
    public static async Task<(int Width, int Height)> SavePngAsync(nint hwnd, string path)
    {
        (byte[] pixels, int w, int h) = Capture(hwnd);
        using var memory = new InMemoryRandomAccessStream();
        BitmapEncoder encoder = await BitmapEncoder.CreateAsync(BitmapEncoder.PngEncoderId, memory).AsTask().ConfigureAwait(false);
        encoder.SetPixelData(BitmapPixelFormat.Bgra8, BitmapAlphaMode.Ignore, (uint)w, (uint)h, 96, 96, pixels);
        await encoder.FlushAsync().AsTask().ConfigureAwait(false);

        memory.Seek(0);
        using Stream source = memory.AsStreamForRead();
        string? dir = Path.GetDirectoryName(Path.GetFullPath(path));
        if (dir is not null)
        {
            Directory.CreateDirectory(dir);
        }

        using (FileStream target = File.Create(path))
        {
            await source.CopyToAsync(target).ConfigureAwait(false);
        }

        return (w, h);
    }

    private static (byte[] Pixels, int Width, int Height) Capture(nint hwnd)
    {
        if (!GetClientRect(hwnd, out Rect r))
        {
            throw new Win32Exception(Marshal.GetLastPInvokeError(), "GetClientRect failed");
        }

        int w = r.Right - r.Left, h = r.Bottom - r.Top;
        if (w <= 0 || h <= 0)
        {
            throw new InvalidOperationException($"the window's client area is {w} x {h}");
        }

        nint screen = GetDC(0);
        nint dc = CreateCompatibleDC(screen);
        nint bitmap = CreateCompatibleBitmap(screen, w, h);
        try
        {
            nint old = SelectObject(dc, bitmap);
            bool printed = PrintWindow(hwnd, dc, PwClientOnly | PwRenderFullContent);
            SelectObject(dc, old); // GetDIBits needs the bitmap out of the DC
            if (!printed)
            {
                throw new InvalidOperationException("PrintWindow failed");
            }

            var info = new BitmapInfoHeader
            {
                Size = (uint)Marshal.SizeOf<BitmapInfoHeader>(),
                Width = w,
                Height = -h, // top-down rows
                Planes = 1,
                BitCount = 32,
            };
            byte[] pixels = new byte[w * h * 4];
            if (GetDIBits(dc, bitmap, 0, (uint)h, pixels, ref info, 0) != h)
            {
                throw new InvalidOperationException("GetDIBits failed");
            }

            return (pixels, w, h);
        }
        finally
        {
            DeleteObject(bitmap);
            DeleteDC(dc);
            _ = ReleaseDC(0, screen);
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Rect
    {
        public int Left;
        public int Top;
        public int Right;
        public int Bottom;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct BitmapInfoHeader
    {
        public uint Size;
        public int Width;
        public int Height;
        public ushort Planes;
        public ushort BitCount;
        public uint Compression;
        public uint SizeImage;
        public int XPelsPerMeter;
        public int YPelsPerMeter;
        public uint ClrUsed;
        public uint ClrImportant;
    }

    [DllImport("user32.dll", SetLastError = true)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetClientRect(nint hwnd, out Rect rect);

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool PrintWindow(nint hwnd, nint hdc, uint flags);

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern nint GetDC(nint hwnd);

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern int ReleaseDC(nint hwnd, nint hdc);

    [DllImport("gdi32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern nint CreateCompatibleDC(nint hdc);

    [DllImport("gdi32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern nint CreateCompatibleBitmap(nint hdc, int width, int height);

    [DllImport("gdi32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern nint SelectObject(nint hdc, nint obj);

    [DllImport("gdi32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DeleteObject(nint obj);

    [DllImport("gdi32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DeleteDC(nint hdc);

    [DllImport("gdi32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern int GetDIBits(nint hdc, nint bitmap, uint start, uint lines, [Out] byte[] bits, ref BitmapInfoHeader info, uint usage);
}
