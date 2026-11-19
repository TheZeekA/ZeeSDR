// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;
using Windows.Storage;
using Windows.Storage.Pickers;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Services;

/// <summary>
/// The system file and folder pickers for an unpackaged app: each picker is tied to the main window
/// (<c>InitializeWithWindow</c>). Null when the user cancels. UI thread only.
/// </summary>
/// <remarks>
/// These pickers fail when the process runs elevated (as administrator). Any exception from them (CsWinRT maps
/// their HRESULTs to <see cref="COMException"/>, <see cref="UnauthorizedAccessException"/>, <see cref="ArgumentException"/>…) is caught: the pick returns null and the status bar says to type the path instead (every path field accepts typed
/// text). Known limitation: Windows App SDK's <c>Microsoft.Windows.Storage.Pickers</c> can replace this later.
/// </remarks>
public sealed class FilePickerService : IFilePicker
{
    /// <summary>The status bar message when a picker can't open.</summary>
    public const string UnavailableMessage = "The file picker isn't available when ZeeSDR runs as administrator — type the path instead";

    private const int MaxExtensionLength = 32;
    private static readonly TimeSpan MessageTime = TimeSpan.FromSeconds(8);

    private readonly nint hwnd;
    private readonly StatusBarViewModel status;
    private readonly Action<string>? log;

    public FilePickerService(nint hwnd, StatusBarViewModel status, Action<string>? log = null)
    {
        this.hwnd = hwnd;
        this.status = status ?? throw new ArgumentNullException(nameof(status));
        this.log = log;
    }

    public async Task<string?> PickFileAsync(IReadOnlyList<string> extensions)
    {
        ArgumentNullException.ThrowIfNull(extensions);
        try
        {
            var picker = new FileOpenPicker { ViewMode = PickerViewMode.List, SuggestedStartLocation = PickerLocationId.DocumentsLibrary };
            foreach (string filter in Filters(extensions))
            {
                picker.FileTypeFilter.Add(filter);
            }

            WinRT.Interop.InitializeWithWindow.Initialize(picker, hwnd);
            StorageFile? file = await picker.PickSingleFileAsync();
            return file?.Path;
        }
#pragma warning disable CA1031 // CsWinRT maps picker HRESULTs to several exception types; none may crash a command.
        catch (Exception e) when (e is not OutOfMemoryException)
#pragma warning restore CA1031
        {
            Unavailable(e);
            return null;
        }
    }

    /// <summary>The system Save dialog with one file type (<paramref name="extension"/> such as <c>.csv</c>); null when cancelled.</summary>
    public async Task<string?> PickSaveFileAsync(string suggestedName, string typeLabel, string extension)
    {
        try
        {
            var picker = new FileSavePicker { SuggestedStartLocation = PickerLocationId.DocumentsLibrary, SuggestedFileName = suggestedName };
            picker.FileTypeChoices.Add(typeLabel, [extension]);
            WinRT.Interop.InitializeWithWindow.Initialize(picker, hwnd);
            StorageFile? file = await picker.PickSaveFileAsync();
            return file?.Path;
        }
#pragma warning disable CA1031 // CsWinRT maps picker HRESULTs to several exception types; none may crash a command.
        catch (Exception e) when (e is not OutOfMemoryException)
#pragma warning restore CA1031
        {
            Unavailable(e);
            return null;
        }
    }

    public async Task<string?> PickFolderAsync()
    {
        try
        {
            var picker = new FolderPicker { ViewMode = PickerViewMode.List, SuggestedStartLocation = PickerLocationId.DocumentsLibrary };
            picker.FileTypeFilter.Add("*");
            WinRT.Interop.InitializeWithWindow.Initialize(picker, hwnd);
            StorageFolder? folder = await picker.PickSingleFolderAsync();
            return folder?.Path;
        }
#pragma warning disable CA1031 // CsWinRT maps picker HRESULTs to several exception types; none may crash a command.
        catch (Exception e) when (e is not OutOfMemoryException)
#pragma warning restore CA1031
        {
            Unavailable(e);
            return null;
        }
    }

    /// <summary>
    /// The picker's filters: each extension as <c>.ext</c> (a missing dot is added); anything a picker would refuse is
    /// skipped. No usable extension (or none given) means any file (<c>*</c>).
    /// </summary>
    public static IReadOnlyList<string> Filters(IReadOnlyList<string> extensions)
    {
        ArgumentNullException.ThrowIfNull(extensions);
        var list = new List<string>();
        foreach (string? raw in extensions)
        {
            string e = (raw ?? "").Trim();
            if (e == "*" || e == ".*")
            {
                return ["*"];
            }

            if (!e.StartsWith('.'))
            {
                e = "." + e;
            }

            if (e.Length is > 1 and <= MaxExtensionLength && e.Skip(1).All(c => char.IsAsciiLetterOrDigit(c) || c is '_' or '-')
                && !list.Contains(e, StringComparer.OrdinalIgnoreCase))
            {
                list.Add(e);
            }
        }

        return list.Count == 0 ? ["*"] : list;
    }

    private void Unavailable(Exception e)
    {
        log?.Invoke($"file picker unavailable: {e.GetType().Name} 0x{e.HResult:X8} {e.Message}");
        status.PostMessage(UnavailableMessage, StatusPriority.Warning, MessageTime);
    }
}
