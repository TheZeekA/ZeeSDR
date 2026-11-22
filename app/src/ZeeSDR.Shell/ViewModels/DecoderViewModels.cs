// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using System.Globalization;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>A table row as shown: one display string per column, and the sentence a screen reader says for it.</summary>
public sealed record DecoderTableRow(long Seq, IReadOnlyList<string> Cells, string Spoken)
{
    // One property per column (a table has at most 12): the view's cell templates bind to them, which needs no indexer binding.
    public string C0 => Cell(0);

    public string C1 => Cell(1);

    public string C2 => Cell(2);

    public string C3 => Cell(3);

    public string C4 => Cell(4);

    public string C5 => Cell(5);

    public string C6 => Cell(6);

    public string C7 => Cell(7);

    public string C8 => Cell(8);

    public string C9 => Cell(9);

    public string C10 => Cell(10);

    public string C11 => Cell(11);

    /// <summary>Redacted (review M-5): the row's text never reaches a log or an exception.</summary>
    public override string ToString() => $"DecoderTableRow {{ Seq = {Seq} (redacted) }}";

    private string Cell(int i) => i < Cells.Count ? Cells[i] : "";
}

/// <summary>
/// A decoder's table view (Phase 4a P7, Task 7): its columns, rows newest first and at most <c>MaxRows</c>, the "Some
/// messages arrived too fast to show" notice for 10 s after a gap, and Copy/Save only for a view that isn't sensitive.
/// A batch inserts only its newest <c>MaxRows</c> rows (4a M5). Cells are formatted by kind: time as local
/// <c>HH:mm:ss</c>, frequency with <see cref="FrequencyText.Short"/>, numbers invariant without grouping (pager
/// numbers aren't quantities). Text is kept only here, in memory (P4, M6). UI thread only.
/// </summary>
public sealed class DecoderTableViewModel : ObservableObject, IDisposable
{
    public static readonly TimeSpan GapNoticeTime = TimeSpan.FromSeconds(10);

    private readonly TimeProvider time;
    private readonly IUiDispatcher ui;
    private readonly TimeZoneInfo zone;
    private bool showGapNotice;
    private ITimer? gapTimer;
    private bool disposed;

    public DecoderTableViewModel(DecoderView view, HelpPack help, TimeProvider time, IUiDispatcher ui, TimeZoneInfo? zone = null)
    {
        View = view ?? throw new ArgumentNullException(nameof(view));
        ArgumentNullException.ThrowIfNull(help);
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.zone = zone ?? TimeZoneInfo.Local;
        GapNoticeText = help.Text(HelpKeys.DecodersViewGap);
        EmptyText = help.Text(HelpKeys.DecodersViewEmpty);
    }

    public DecoderView View { get; }

    public IReadOnlyList<DecoderColumn> Columns => View.Columns;

    public ObservableCollection<DecoderTableRow> Rows { get; } = [];

    public bool IsEmpty => Rows.Count == 0;

    /// <summary>A sensitive view (pager messages) offers no Copy, Save or Export (P4).</summary>
    public bool CanCopy => !View.Sensitive;

    public bool CanSave => !View.Sensitive;

    public string GapNoticeText { get; }

    public string EmptyText { get; }

    /// <summary>True for <see cref="GapNoticeTime"/> after rows were dropped before they could be read.</summary>
    public bool ShowGapNotice
    {
        get => showGapNotice;
        private set => SetProperty(ref showGapNotice, value);
    }

    /// <summary>Adds a batch (oldest first): only its newest <c>MaxRows</c>, each at the top; the oldest rows past <c>MaxRows</c> go.</summary>
    public void Add(RowBatch batch, bool gap)
    {
        ArgumentNullException.ThrowIfNull(batch);
        if (disposed)
        {
            return;
        }

        int max = Math.Max(1, View.MaxRows);
        bool skipped = gap || batch.Rows.Count > max;
        foreach (DecoderRow r in batch.Rows.Skip(Math.Max(0, batch.Rows.Count - max)))
        {
            Rows.Insert(0, Format(r));
        }

        while (Rows.Count > max)
        {
            Rows.RemoveAt(Rows.Count - 1);
        }

        OnPropertyChanged(nameof(IsEmpty));
        if (skipped)
        {
            ShowGapNotice = true;
            gapTimer ??= time.CreateTimer(_ => ui.Post(() => ShowGapNotice = false), null, Timeout.InfiniteTimeSpan, Timeout.InfiniteTimeSpan);
            gapTimer.Change(GapNoticeTime, Timeout.InfiniteTimeSpan);
        }
    }

    /// <summary>Forgets every row (a new generation, the decoder turned off, or exit).</summary>
    public void Clear()
    {
        Rows.Clear();
        ShowGapNotice = false;
        OnPropertyChanged(nameof(IsEmpty));
    }

    public void Dispose()
    {
        disposed = true;
        gapTimer?.Dispose();
        Clear();
    }

    /// <summary>A cell as shown, by its column's kind.</summary>
    public string FormatCell(CellKind kind, DecoderCell c) => kind switch
    {
        CellKind.Text => c.Text ?? "",
        CellKind.Time when c.Number is double ms => TimeZoneInfo.ConvertTime(DateTimeOffset.FromUnixTimeMilliseconds((long)ms), zone)
            .ToString("HH:mm:ss", CultureInfo.InvariantCulture),
        CellKind.Frequency when c.Number is double hz => FrequencyText.Short(hz, UiFormat.Culture),
        CellKind.Number when c.Number is double n => Number(n),
        _ => "",
    };

    /// <summary>A number without grouping: whole numbers as integers, others with up to 3 decimals.</summary>
    public static string Number(double n) =>
        Math.Abs(n) < 1e15 && n == Math.Floor(n) ? ((long)n).ToString(CultureInfo.InvariantCulture) : n.ToString("0.###", CultureInfo.InvariantCulture).Replace('.', UiFormat.DecimalSeparator);

    private DecoderTableRow Format(DecoderRow r)
    {
        var cells = new string[Columns.Count];
        var spoken = new List<string>(Columns.Count);
        for (int i = 0; i < Columns.Count; i++)
        {
            cells[i] = i < r.Cells.Count ? FormatCell(Columns[i].Kind, r.Cells[i]) : "";
            spoken.Add(Columns[i].Title + " " + cells[i]);
        }

        return new DecoderTableRow(r.Seq, cells, string.Join(", ", spoken));
    }
}

/// <summary>
/// A decoder's log view: one line per row, oldest first, at most <c>MaxRows</c>. <see cref="FollowTail"/> stays true
/// (the view scrolls to the newest line) until the view reports the user scrolled up, and is true again at the bottom.
/// UI thread only.
/// </summary>
public sealed class DecoderLogViewModel : ObservableObject
{
    private bool followTail = true;

    public DecoderLogViewModel(DecoderView view)
    {
        View = view ?? throw new ArgumentNullException(nameof(view));
    }

    public DecoderView View { get; }

    public ObservableCollection<string> Lines { get; } = [];

    public bool IsEmpty => Lines.Count == 0;

    public bool FollowTail
    {
        get => followTail;
        private set => SetProperty(ref followTail, value);
    }

    public void Add(RowBatch batch)
    {
        ArgumentNullException.ThrowIfNull(batch);
        int max = Math.Max(1, View.MaxRows);
        foreach (DecoderRow r in batch.Rows.Skip(Math.Max(0, batch.Rows.Count - max)))
        {
            Lines.Add(r.Cells.Count > 0 ? r.Cells[0].Text ?? "" : "");
        }

        while (Lines.Count > max)
        {
            Lines.RemoveAt(0);
        }

        OnPropertyChanged(nameof(IsEmpty));
    }

    /// <summary>The view was scrolled: false while the user reads older lines, true again at the bottom.</summary>
    public void OnScrolled(bool atBottom) => FollowTail = atBottom;

    public void Clear()
    {
        Lines.Clear();
        OnPropertyChanged(nameof(IsEmpty));
    }
}

/// <summary>A decoder's meter view (<c>compass</c> or <c>level</c>): the value and quality from the telemetry keys <c>describe</c> names.</summary>
public sealed class DecoderMeterViewModel : ObservableObject
{
    private double? value;
    private double? quality;

    public DecoderMeterViewModel(DecoderView view)
    {
        View = view ?? throw new ArgumentNullException(nameof(view));
    }

    public DecoderView View { get; }

    public string Style => View.MeterStyle ?? "level";

    public double? Value
    {
        get => value;
        private set => SetProperty(ref this.value, value);
    }

    public double? Quality
    {
        get => quality;
        private set => SetProperty(ref quality, value);
    }

    /// <summary>A telemetry update of the decoder: the keys named in <c>MeterKeys</c> ("value", "quality") are read; a non-number clears.</summary>
    public void OnTelemetry(string key, JsonElement v)
    {
        double? n = v.ValueKind == JsonValueKind.Number && v.TryGetDouble(out double d) && double.IsFinite(d) ? d : null;
        if (View.MeterKeys.TryGetValue("value", out string? vk) && vk == key)
        {
            Value = n;
        }

        if (View.MeterKeys.TryGetValue("quality", out string? qk) && qk == key)
        {
            Quality = n;
        }

        // "locked" (a Bool readout of the compass decoder): no lock means no bearing, never the last one
        if (key == "locked" && Style == "compass" && v.ValueKind != JsonValueKind.True)
        {
            Value = null;
        }
    }
}

/// <summary>
/// One enabled decoder's tab in the output pane: its title, state and status, and its table, log, meter and image views
/// (4b: pictures, and the Meteor colour composite). It follows a <see cref="DecoderOutputClient"/>. UI thread only.
/// </summary>
public sealed class DecoderTabViewModel : ObservableObject, IDisposable
{
    /// <summary>The id of the composed colour view.</summary>
    public const string ColourView = "colour";

    private readonly DecoderOutputClient client;
    private readonly Dictionary<string, long> imageGeneration = new(StringComparer.Ordinal);
    private string mode = "";
    private bool disposed;

    public DecoderTabViewModel(DecoderInfo info, DecoderOutputClient client, HelpPack help, TimeProvider time, IUiDispatcher ui, TimeZoneInfo? zone = null,
        PictureSaver? saver = null, Func<bool>? autoSave = null)
    {
        Info = info ?? throw new ArgumentNullException(nameof(info));
        this.client = client ?? throw new ArgumentNullException(nameof(client));
        ArgumentNullException.ThrowIfNull(help);
        Title = client.Description?.Title ?? info.Instance;
        bool sstv = info.HelpPrefix == "sstv";
        foreach (DecoderView v in client.Description?.Views ?? [])
        {
            object? vm = v.Kind switch
            {
                DecoderViewKind.Table => new DecoderTableViewModel(v, help, time, ui, zone),
                DecoderViewKind.Log => new DecoderLogViewModel(v),
                DecoderViewKind.Meter => new DecoderMeterViewModel(v),
                DecoderViewKind.Image when saver is not null => new DecoderImageViewModel(v, info.HelpPrefix, sstv ? () => mode : () => v.Id, help, saver,
                    autoSave ?? (() => true), time, ui),
                _ => null,
            };
            if (vm is not null)
            {
                Views.Add(vm);
            }
        }

        if (saver is not null && Image(ColourComposer.BlueChannelView) is { } blue && Image(ColourComposer.GreenChannelView) is { } green
            && blue.Width == green.Width && blue.Format == PixelFormat.Gray8 && green.Format == PixelFormat.Gray8)
        {
            // The Meteor colour picture is built here from two channels (Q4.4); it is an image view of its own.
            var view = new DecoderView(ColourView, DecoderViewKind.Image, help.Text("decoders.colour.title"), false, [], 0, blue.Width, PixelFormat.Rgb8,
                Math.Max(blue.View.MaxHeight, green.View.MaxHeight), null, new Dictionary<string, string>());
            Views.Add(new DecoderImageViewModel(view, info.HelpPrefix, () => ColourView, help, saver, autoSave ?? (() => true), time, ui));
        }

        client.ImageArrived += OnImage;
        client.RowsArrived += OnRows;
        client.ViewReset += OnReset;
        client.StateChanged += OnState;
    }

    public DecoderInfo Info { get; }

    public string Instance => Info.Instance;

    public string Title { get; }

    public DecoderState State => client.State;

    public string Status => client.Status ?? "";

    /// <summary>The views: <see cref="DecoderTableViewModel"/>, <see cref="DecoderLogViewModel"/> and <see cref="DecoderMeterViewModel"/>.</summary>
    public ObservableCollection<object> Views { get; } = [];

    public DecoderTableViewModel? Table(string viewId) => Views.OfType<DecoderTableViewModel>().FirstOrDefault(t => t.View.Id == viewId);

    public DecoderLogViewModel? Log(string viewId) => Views.OfType<DecoderLogViewModel>().FirstOrDefault(t => t.View.Id == viewId);

    public DecoderImageViewModel? Image(string viewId) => Views.OfType<DecoderImageViewModel>().FirstOrDefault(t => t.View.Id == viewId);

    /// <summary>A telemetry update of this decoder: the client's doorbell and state, and the meters.</summary>
    public void OnTelemetry(string key, JsonElement v)
    {
        client.OnTelemetry(key, v);
        if (key == "mode" && v.ValueKind == JsonValueKind.String)
        {
            mode = DecoderText.Clean(v.GetString(), 40); // the SSTV mode names the saved file
        }

        foreach (DecoderMeterViewModel m in Views.OfType<DecoderMeterViewModel>())
        {
            m.OnTelemetry(key, v);
        }
    }

    /// <summary>Forgets the rows of every sensitive view (the decoder is turning off; P4).</summary>
    public void ClearSensitive()
    {
        foreach (DecoderTableViewModel t in Views.OfType<DecoderTableViewModel>().Where(t => t.View.Sensitive))
        {
            t.Clear();
        }

        foreach (DecoderLogViewModel l in Views.OfType<DecoderLogViewModel>().Where(l => l.View.Sensitive))
        {
            l.Clear();
        }
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        client.ImageArrived -= OnImage;
        client.RowsArrived -= OnRows;
        client.ViewReset -= OnReset;
        client.StateChanged -= OnState;
        // every picture with rows is saved before the decoder is gone: all writes start, then one wait with one deadline
        DecoderImageViewModel.WaitForWrites([.. Views.OfType<DecoderImageViewModel>().ToList().SelectMany(i => i.BeginDispose())]);

        foreach (DecoderTableViewModel t in Views.OfType<DecoderTableViewModel>())
        {
            t.Dispose(); // every row goes with the tab (memory only)
        }

        foreach (DecoderLogViewModel l in Views.OfType<DecoderLogViewModel>())
        {
            l.Clear();
        }
    }

    private void OnRows(DecoderView v, RowBatch batch, bool gap)
    {
        if (disposed)
        {
            return;
        }

        if (v.Kind == DecoderViewKind.Table)
        {
            Table(v.Id)?.Add(batch, gap);
        }
        else
        {
            Log(v.Id)?.Add(batch);
        }
    }

    private void OnReset(DecoderView v)
    {
        Table(v.Id)?.Clear();
        Log(v.Id)?.Clear();
        if (Image(v.Id) is { } img)
        {
            imageGeneration.Remove(v.Id);
            img.Clear();
            if (v.Id is ColourComposer.BlueChannelView or ColourComposer.GreenChannelView)
            {
                Image(ColourView)?.Clear();
            }
        }
    }

    private void OnImage(DecoderView v, ImageChunk c)
    {
        if (disposed || Image(v.Id) is not { } img)
        {
            return;
        }

        imageGeneration[v.Id] = c.Generation;
        img.Append(c);
        if (v.Id is ColourComposer.BlueChannelView or ColourComposer.GreenChannelView)
        {
            Compose();
        }
    }

    /// <summary>Adds the rows both channels now have to the colour picture, only while their generations agree.</summary>
    private void Compose()
    {
        if (Image(ColourView) is not { } colour || Image(ColourComposer.BlueChannelView) is not { } blue || Image(ColourComposer.GreenChannelView) is not { } green
            || !imageGeneration.TryGetValue(blue.View.Id, out long gb) || !imageGeneration.TryGetValue(green.View.Id, out long gg) || gb != gg)
        {
            return;
        }

        byte[]? rgb = ColourComposer.Compose(blue.Pixels.Span, blue.Height, green.Pixels.Span, green.Height, blue.Width, colour.Height, out int rows);
        if (rgb is not null && rows > 0)
        {
            colour.Append(new ImageChunk(gb, blue.Width, Math.Max(blue.Height, green.Height), PixelFormat.Rgb8, colour.Height, rows, rgb));
        }
    }

    private void OnState()
    {
        OnPropertyChanged(nameof(State));
        OnPropertyChanged(nameof(Status));
    }
}

/// <summary>
/// The output pane under the waterfall (P7): a tab per enabled decoder, hidden while none is, and its height (120–600
/// DIP, saved in <c>shell.json</c>). UI thread only.
/// </summary>
public sealed class DecoderOutputPaneViewModel : ObservableObject
{
    private readonly Storage.AppSettingsStore store;
    private DecoderTabViewModel? selected;

    public DecoderOutputPaneViewModel(Storage.AppSettingsStore store)
    {
        this.store = store ?? throw new ArgumentNullException(nameof(store));
    }

    public ObservableCollection<DecoderTabViewModel> Tabs { get; } = [];

    /// <summary>The copy the views read (the compass's sentences).</summary>
    public HelpPack Help { get; init; } = HelpPack.Embedded;

    public bool IsVisible => Tabs.Count > 0;

    public DecoderTabViewModel? SelectedTab
    {
        get => selected;
        set => SetProperty(ref selected, value);
    }

    /// <summary>The pane's height, clamped to 120–600 DIP and saved.</summary>
    public double Height
    {
        get => store.Current.DecoderPaneHeight;
        set
        {
            double h = double.IsFinite(value) ? Math.Clamp(value, Storage.AppSettings.MinDecoderPaneHeight, Storage.AppSettings.MaxDecoderPaneHeight)
                : Storage.AppSettings.DefaultDecoderPaneHeight;
            if (h != store.Current.DecoderPaneHeight)
            {
                store.Update(s => s.DecoderPaneHeight = h);
                OnPropertyChanged();
            }
        }
    }

    public DecoderTabViewModel? Tab(string instance) => Tabs.FirstOrDefault(t => t.Instance == instance);

    /// <summary>Adds (or replaces) a decoder's tab and selects it.</summary>
    public void Add(DecoderTabViewModel tab)
    {
        ArgumentNullException.ThrowIfNull(tab);
        Remove(tab.Instance);
        Tabs.Add(tab);
        SelectedTab = tab;
        OnPropertyChanged(nameof(IsVisible));
    }

    /// <summary>Removes a decoder's tab and forgets its rows.</summary>
    public void Remove(string instance)
    {
        if (Tab(instance) is not { } t)
        {
            return;
        }

        Tabs.Remove(t);
        t.Dispose();
        if (ReferenceEquals(selected, t))
        {
            SelectedTab = Tabs.Count > 0 ? Tabs[0] : null;
        }

        OnPropertyChanged(nameof(IsVisible));
    }

    /// <summary>Every tab goes (exit): their rows are forgotten.</summary>
    public void Clear()
    {
        foreach (DecoderTabViewModel t in Tabs.ToList())
        {
            Remove(t.Instance);
        }
    }
}
