// SPDX-License-Identifier: GPL-3.0-or-later
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// A decoder's picture (Phase 4b Task 6, 4a P7 and P9): the rows that arrived so far in one growing buffer, Fit / 100 %,
/// Rotate 180 degrees, "Save picture..." (disabled while empty) and automatic saving. A picture ends, and is saved as PNG
/// when "Save pictures automatically" is on, after 120 s with no new row (and at least 64 rows), when the generation
/// changes (<see cref="Clear"/>) and when the decoder turns off (<see cref="Dispose"/>, which waits for the file). PNG
/// encoding and writing run on the thread pool. Pictures are the one decoded content that is saved: that is their point.
/// UI thread only.
/// </summary>
public sealed class DecoderImageViewModel : ObservableObject, IDisposable
{
    /// <summary>A picture is saved on its own only when it has at least this many rows.</summary>
    public const int MinAutoSaveRows = 64;

    /// <summary>A picture ends this long after its last row.</summary>
    public static readonly TimeSpan IdleTime = TimeSpan.FromSeconds(120);

    private const int HardMaxRows = 8192;
    private static readonly TimeSpan ExitWait = TimeSpan.FromSeconds(10);

    private readonly string prefix;
    private readonly Func<string> label;
    private readonly HelpPack help;
    private readonly PictureSaver saver;
    private readonly Func<bool> autoSave;
    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private readonly int maxRows;
    private readonly List<Task> pending = [];
    private ITimer? idleTimer;
    private byte[] buffer = [];
    private int rows;
    private int savedRows;
    private bool rotate;
    private bool fit = true;
    private bool saving;
    private bool disposed;
    private int generation;
    private string pictureLabel = "";
    private string? message;

    public DecoderImageViewModel(DecoderView view, string prefix, Func<string> label, HelpPack help, PictureSaver saver, Func<bool> autoSave,
        TimeProvider time, IUiDispatcher ui)
    {
        View = view ?? throw new ArgumentNullException(nameof(view));
        this.prefix = prefix ?? throw new ArgumentNullException(nameof(prefix));
        this.label = label ?? throw new ArgumentNullException(nameof(label));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        this.saver = saver ?? throw new ArgumentNullException(nameof(saver));
        this.autoSave = autoSave ?? throw new ArgumentNullException(nameof(autoSave));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        maxRows = view.MaxHeight > 0 ? Math.Min(view.MaxHeight, HardMaxRows) : HardMaxRows;
        SaveCommand = new AsyncRelayCommand(SaveAsync, () => rows > 0 && !saving && !disposed);
    }

    public DecoderView View { get; }

    public string Title => View.Title;

    public int Width => View.Width;

    public PixelFormat Format => View.Format;

    public int BytesPerPixel => View.BytesPerPixel;

    /// <summary>Rows received so far.</summary>
    public int Height => rows;

    public bool IsEmpty => rows == 0;

    /// <summary>The pixels of the rows received, top to bottom (<c>Height × Width × BytesPerPixel</c> bytes).</summary>
    public ReadOnlyMemory<byte> Pixels => buffer.AsMemory(0, rows * Width * BytesPerPixel);

    /// <summary>The picture is shown turned half a turn (northbound passes arrive upside down); a manual save keeps it.</summary>
    public bool Rotate180
    {
        get => rotate;
        set => SetProperty(ref rotate, value);
    }

    /// <summary>Shrink the picture to the window (true), or show it at 100 %.</summary>
    public bool Fit
    {
        get => fit;
        set => SetProperty(ref fit, value);
    }

    /// <summary>The last save's sentence (the file, or why not), or null.</summary>
    public string? Message
    {
        get => message;
        private set => SetProperty(ref message, value);
    }

    public IAsyncRelayCommand SaveCommand { get; }

    /// <summary>Rows were added: the first new row and how many. Raised on the UI thread.</summary>
    public event Action<int, int>? RowsAdded;

    /// <summary>The picture was cleared (a new picture starts).</summary>
    public event Action? Cleared;

    /// <summary>Adds a chunk (its width, format and size were checked by the protocol parser; they are checked again here).</summary>
    public void Append(ImageChunk c)
    {
        ArgumentNullException.ThrowIfNull(c);
        if (disposed || c.Width != Width || c.Format != Format || c.RowCount <= 0 || c.FromRow < 0 || c.FromRow >= maxRows)
        {
            return;
        }

        int bpp = BytesPerPixel;
        int count = Math.Min(c.RowCount, maxRows - c.FromRow);
        long need = (long)count * Width * bpp;
        if (need > c.Pixels.Length)
        {
            return;
        }

        int end = c.FromRow + count;
        long size = (long)end * Width * bpp;
        if (size > buffer.Length)
        {
            long cap = Math.Max(size, Math.Min((long)maxRows * Width * bpp, Math.Max(256L * Width * bpp, buffer.Length * 2L)));
            Array.Resize(ref buffer, (int)cap); // new bytes are zero: a gap is black
        }

        Buffer.BlockCopy(c.Pixels, 0, buffer, c.FromRow * Width * bpp, (int)need);
        int before = rows;
        if (before == 0 || pictureLabel.Length == 0)
        {
            pictureLabel = label(); // the name belongs to the picture's start (an SSTV mode is gone again when it ends)
        }

        rows = Math.Max(rows, end);
        OnPropertyChanged(nameof(Height));
        if (before == 0)
        {
            OnPropertyChanged(nameof(IsEmpty));
            SaveCommand.NotifyCanExecuteChanged();
        }

        RowsAdded?.Invoke(c.FromRow, count);
        RestartIdle();
    }

    /// <summary>A new picture starts: the old one is saved first when it is long enough and has new rows.</summary>
    public void Clear()
    {
        if (disposed)
        {
            return;
        }

        idleTimer?.Change(Timeout.InfiniteTimeSpan, Timeout.InfiniteTimeSpan);
        SaveInBackgroundIfDue();
        buffer = [];
        rows = 0;
        savedRows = 0;
        generation++;
        pictureLabel = "";
        OnPropertyChanged(nameof(Height));
        OnPropertyChanged(nameof(IsEmpty));
        SaveCommand.NotifyCanExecuteChanged();
        Cleared?.Invoke();
    }

    /// <summary>Save picture...: writes the picture as shown (turned when Rotate 180 is on). Does nothing while empty.</summary>
    public async Task SaveAsync()
    {
        if (disposed || rows == 0 || saving)
        {
            return;
        }

        saving = true;
        SaveCommand.NotifyCanExecuteChanged();
        byte[] snap = buffer.AsSpan(0, rows * Width * BytesPerPixel).ToArray();
        int n = rows;
        bool turn = rotate;
        string lbl = PictureLabel();
        int gen = generation;
        try
        {
            Task<PictureSaveResult> write = Task.Run(() => Write(snap, n, turn, lbl));
            Track(write);
            PictureSaveResult r = await write.ConfigureAwait(true);
            if (!disposed && gen == generation) // a picture cleared meanwhile has nothing to record
            {
                Message = r.Message;
                if (r.Ok)
                {
                    savedRows = Math.Max(savedRows, n);
                }
            }
        }
        finally
        {
            saving = false;
            SaveCommand.NotifyCanExecuteChanged();
        }
    }

    public void Dispose() => WaitForWrites(BeginDispose());

    /// <summary>Waits for the writes that <see cref="BeginDispose"/> returned, all under one shared deadline.</summary>
    internal static void WaitForWrites(Task[] waits)
    {
        try
        {
            Task.WaitAll(waits, ExitWait); // the picture is on disk before the decoder is gone
        }
        catch (AggregateException)
        {
            // Write never throws; nothing to report
        }
    }

    /// <summary>
    /// Stops the picture and starts its last write without waiting. Returns every write that is not finished (the ones in
    /// flight, a manual save included, and this one) so several pictures can be waited for together.
    /// </summary>
    internal Task[] BeginDispose()
    {
        if (disposed)
        {
            return [];
        }

        idleTimer?.Dispose();
        idleTimer = null;
        Task[] waits;
        lock (pending)
        {
            waits = [.. pending.Where(p => !p.IsCompleted)];
        }

        if (DueForAutoSave())
        {
            byte[] snap = buffer.AsSpan(0, rows * Width * BytesPerPixel).ToArray();
            int n = rows;
            string lbl = PictureLabel();
            Task t = Task.Run(() => Write(snap, n, false, lbl));
            waits = [.. waits, t];
        }

        disposed = true;
        buffer = [];
        rows = 0;
        return waits;
    }

    private string PictureLabel() => pictureLabel.Length > 0 ? pictureLabel : label();

    private void Track(Task t)
    {
        lock (pending)
        {
            pending.RemoveAll(p => p.IsCompleted);
            pending.Add(t);
        }
    }

    private bool DueForAutoSave() => rows >= MinAutoSaveRows && rows > savedRows && autoSave();

    private void SaveInBackgroundIfDue()
    {
        if (!DueForAutoSave())
        {
            return;
        }

        byte[] snap = buffer.AsSpan(0, rows * Width * BytesPerPixel).ToArray();
        int n = rows;
        savedRows = n;
        string lbl = PictureLabel();
        Task t = Task.Run(() =>
        {
            PictureSaveResult r = Write(snap, n, false, lbl);
            ui.Post(() =>
            {
                if (!disposed)
                {
                    Message = r.Message;
                }
            });
        });
        Track(t);
    }

    private PictureSaveResult Write(byte[] pixels, int n, bool turn, string lbl)
    {
        try
        {
            byte[] data = turn ? PngEncoder.Rotate180(pixels, Width, n, BytesPerPixel) : pixels;
            return saver.Save(PngEncoder.Encode(data, Width, n, Format), prefix, lbl);
        }
        catch (Exception e) when (e is ArgumentException or OverflowException or OutOfMemoryException or InvalidOperationException)
        {
            return new PictureSaveResult(false, null, help.Text(HelpKeys.DecodersPictureFailed).Replace("{folder}", saver.Folder, StringComparison.Ordinal));
        }
    }

    private void RestartIdle()
    {
        idleTimer ??= time.CreateTimer(_ => ui.Post(OnIdle), null, Timeout.InfiniteTimeSpan, Timeout.InfiniteTimeSpan);
        idleTimer.Change(IdleTime, Timeout.InfiniteTimeSpan);
    }

    private void OnIdle()
    {
        if (!disposed)
        {
            SaveInBackgroundIfDue();
        }
    }
}
