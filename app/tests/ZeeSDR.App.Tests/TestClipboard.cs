// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;

namespace ZeeSDR.App.Tests;

/// <summary>The Windows clipboard's Unicode text, for tests that check nothing was copied (Win32; no WinForms). DllImport, not LibraryImport: the tests don't allow unsafe code.</summary>
internal static class TestClipboard
{
    private const uint CfUnicodeText = 13;
    private const uint GmemMoveable = 0x0002;

    public static void SetText(string text)
    {
        for (int attempt = 0; attempt < 20; attempt++)
        {
            if (OpenClipboard(0))
            {
                try
                {
                    EmptyClipboard();
                    nint mem = GlobalAlloc(GmemMoveable, (nuint)((text.Length + 1) * 2));
                    nint p = GlobalLock(mem);
                    Marshal.Copy(text.ToCharArray(), 0, p, text.Length);
                    Marshal.WriteInt16(p, text.Length * 2, 0);
                    GlobalUnlock(mem);
                    SetClipboardData(CfUnicodeText, mem);
                    return;
                }
                finally
                {
                    CloseClipboard();
                }
            }

            Thread.Sleep(50);
        }

        throw new AssertFailedException("the clipboard stayed busy");
    }

    public static string? GetText()
    {
        for (int attempt = 0; attempt < 20; attempt++)
        {
            if (OpenClipboard(0))
            {
                try
                {
                    nint h = GetClipboardData(CfUnicodeText);
                    if (h == 0)
                    {
                        return null;
                    }

                    nint p = GlobalLock(h);
                    try
                    {
                        return Marshal.PtrToStringUni(p);
                    }
                    finally
                    {
                        GlobalUnlock(h);
                    }
                }
                finally
                {
                    CloseClipboard();
                }
            }

            Thread.Sleep(50);
        }

        throw new AssertFailedException("the clipboard stayed busy");
    }

    [DllImport("user32.dll", SetLastError = true)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool OpenClipboard(nint owner);

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool CloseClipboard();

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool EmptyClipboard();

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern nint SetClipboardData(uint format, nint mem);

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern nint GetClipboardData(uint format);

    [DllImport("kernel32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern nint GlobalAlloc(uint flags, nuint bytes);

    [DllImport("kernel32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern nint GlobalLock(nint mem);

    [DllImport("kernel32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GlobalUnlock(nint mem);
}
