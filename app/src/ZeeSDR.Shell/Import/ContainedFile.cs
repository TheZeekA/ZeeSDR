// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace ZeeSDR.Shell.Import;

/// <summary>
/// Opens files of an untrusted folder so that a link can't redirect the read, even one swapped in after an earlier
/// attribute check. The last path component is opened without following a reparse point
/// (<c>FILE_FLAG_OPEN_REPARSE_POINT</c>), and a handle that is a reparse point is refused. The handle's final path
/// (<c>GetFinalPathNameByHandleW</c>) must then be exactly the expected path under the folder's own final path, which
/// catches a link anywhere higher up the path.
/// </summary>
internal static class ContainedFile
{
    private const uint GenericRead = 0x80000000;
    private const uint FileReadAttributes = 0x80;
    private const uint OpenReparsePoint = 0x00200000;
    private const uint BackupSemantics = 0x02000000;
    private const uint OpenExisting = 3;

    /// <summary>True when <paramref name="full"/> lies strictly inside <paramref name="root"/> (which may be a drive root such as <c>E:\</c>).</summary>
    public static bool IsInside(string root, string full)
    {
        ArgumentNullException.ThrowIfNull(root);
        ArgumentNullException.ThrowIfNull(full);
        string prefix = WithSeparator(root);
        return full.Length > prefix.Length && full.StartsWith(prefix, StringComparison.OrdinalIgnoreCase);
    }

    /// <summary><paramref name="dir"/> with exactly one trailing separator (<c>E:\</c> stays <c>E:\</c>).</summary>
    public static string WithSeparator(string dir) =>
        Path.EndsInDirectorySeparator(dir) ? dir : dir + Path.DirectorySeparatorChar;

    /// <summary>The final path (links resolved) of an existing directory, or null. The chosen folder itself may be a link.</summary>
    public static string? DirectoryFinalPath(string dir)
    {
        using SafeFileHandle h = CreateFile(dir, FileReadAttributes, FileShare.ReadWrite | FileShare.Delete, IntPtr.Zero, OpenExisting, BackupSemantics, IntPtr.Zero);
        return h.IsInvalid ? null : FinalPath(h);
    }

    /// <summary>
    /// Opens <paramref name="full"/> (the folder's <paramref name="rel"/>) for reading, or returns null when it is missing,
    /// a link, or resolves anywhere but <c>rootFinal\rel</c>.
    /// </summary>
    public static FileStream? OpenRead(string rootFinal, string full, string rel)
    {
        SafeFileHandle h = Open(rootFinal, full, rel, directory: false);
        if (h.IsInvalid)
        {
            h.Dispose();
            return null;
        }

        try
        {
            return new FileStream(h, FileAccess.Read);
        }
        catch
        {
            h.Dispose();
            throw;
        }
    }

    /// <summary>True when <paramref name="full"/> is a directory that is not a link and resolves to <c>rootFinal\rel</c>.</summary>
    public static bool IsPlainDirectory(string rootFinal, string full, string rel)
    {
        using SafeFileHandle h = Open(rootFinal, full, rel, directory: true);
        return !h.IsInvalid;
    }

    /// <summary>A checked handle, or an invalid one.</summary>
    private static SafeFileHandle Open(string rootFinal, string full, string rel, bool directory)
    {
        SafeFileHandle h = CreateFile(full, directory ? FileReadAttributes : GenericRead, FileShare.ReadWrite | FileShare.Delete, IntPtr.Zero,
            OpenExisting, OpenReparsePoint | (directory ? BackupSemantics : 0), IntPtr.Zero);
        if (h.IsInvalid)
        {
            return h;
        }

        bool ok;
        try
        {
            FileAttributes a = File.GetAttributes(h);
            string expected = WithSeparator(rootFinal) + rel.TrimStart(Path.DirectorySeparatorChar);
            ok = (a & FileAttributes.ReparsePoint) == 0 && ((a & FileAttributes.Directory) != 0) == directory &&
                FinalPath(h) is { } final && string.Equals(final, expected, StringComparison.OrdinalIgnoreCase);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            ok = false;
        }

        if (ok)
        {
            return h;
        }

        h.Dispose();
        return new SafeFileHandle(IntPtr.Zero, ownsHandle: false);
    }

    /// <summary>The handle's final DOS path without the <c>\\?\</c> prefix (<c>\\?\UNC\server</c> becomes <c>\\server</c>), or null.</summary>
    private static string? FinalPath(SafeFileHandle h)
    {
        char[] buffer = new char[512];
        for (int attempt = 0; attempt < 3; attempt++)
        {
            uint n = GetFinalPathNameByHandle(h, buffer, (uint)buffer.Length, 0);
            if (n == 0)
            {
                return null;
            }

            if (n < buffer.Length)
            {
                string s = new(buffer, 0, (int)n);
                if (s.StartsWith(@"\\?\UNC\", StringComparison.OrdinalIgnoreCase))
                {
                    return @"\\" + s[8..];
                }

                return s.StartsWith(@"\\?\", StringComparison.Ordinal) ? s[4..] : s;
            }

            buffer = new char[n + 1];
        }

        return null;
    }

    [DllImport("kernel32.dll", EntryPoint = "CreateFileW", CharSet = CharSet.Unicode, SetLastError = true)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern SafeFileHandle CreateFile(string name, uint access, FileShare share, IntPtr security, uint disposition, uint flags, IntPtr template);

    [DllImport("kernel32.dll", EntryPoint = "GetFinalPathNameByHandleW", CharSet = CharSet.Unicode, SetLastError = true)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern uint GetFinalPathNameByHandle(SafeFileHandle handle, [Out] char[] path, uint length, uint flags);
}
