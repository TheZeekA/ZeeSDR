// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Storage;

/// <summary>
/// Loads and saves <c>shell.json</c>. <see cref="Current"/> is read and changed only on the UI thread. Changes are saved
/// 500 ms after the last one: the timer posts to the UI thread, which serialises a snapshot, and the file is written
/// on the thread pool (temp file then rename). A damaged file is set aside and never crashes the app.
/// </summary>
/// <remarks>
/// <c>Current.Display</c> holds the <c>app.display</c> values, but this store does not own how they are shown. The
/// settings panel (Task 8) rebuilds <see cref="AppDisplaySchema.Build"/> from <c>Current.Display</c>, and its
/// <c>minDb</c>/<c>maxDb</c> visibility (<c>autoLevels==false</c>) is a snapshot taken at build time, so whoever
/// applies a <c>Display</c> change must rebuild the descriptors (or re-evaluate <c>visibleWhen</c>) when
/// <c>AutoLevels</c> changes.
/// </remarks>
public sealed class AppSettingsStore : IDisposable
{
    /// <summary>How long after the last change the file is written.</summary>
    public static readonly TimeSpan SaveDelay = TimeSpan.FromMilliseconds(500);

    private const string SaveFailedMessage = "ZeeSDR could not save your settings. It will try again after your next change.";

    private readonly AppPaths paths;
    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private readonly Action<string> log;
    private ITimer? timer;
    private bool dirty;
    private bool failing;
    private bool disposed;
    private int writeAttempts;
    private Task writeChain = Task.CompletedTask;

    public AppSettingsStore(AppPaths paths, IUiDispatcher ui, TimeProvider time, Action<string> log)
    {
        this.paths = paths ?? throw new ArgumentNullException(nameof(paths));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        this.log = log ?? throw new ArgumentNullException(nameof(log));
        Current = new AppSettings();
    }

    /// <summary>Raised once per failure streak (until a save succeeds), on the UI thread, with a plain-language message.</summary>
    public event Action<string>? SaveFailed;

    /// <summary>The settings. Read and mutate only on the UI thread, and mutate through <see cref="Update"/>.</summary>
    public AppSettings Current { get; private set; }

    /// <summary>Completes when every queued write has finished. For tests.</summary>
    internal Task IdleTask => writeChain;

    /// <summary>How many times a file write was attempted. For tests.</summary>
    internal int WriteAttempts => Volatile.Read(ref writeAttempts);

    /// <summary>Reads <c>shell.json</c>. A missing file gives defaults. A damaged one is renamed aside and defaults are used.</summary>
    public void Load()
    {
        AppSettings loaded = new();
        try
        {
            string? text = AtomicFile.ReadAllTextBounded(paths.ShellJson);
            if (text is not null)
            {
                loaded = Parse(text);
            }
        }
        catch (Exception e) when (e is InvalidDataException or JsonException)
        {
            log($"shell.json is damaged ({e.Message}); starting with default settings.");
            CorruptFile.MoveAside(paths.ShellJson, time, log);
            loaded = new AppSettings();
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log($"shell.json could not be read ({e.Message}); starting with default settings.");
            loaded = new AppSettings();
        }

        loaded.Sanitize();
        Current = loaded;
        dirty = false;
    }

    /// <summary>Applies <paramref name="change"/> to <see cref="Current"/> and schedules a save 500 ms after the last change.</summary>
    public void Update(Action<AppSettings> change)
    {
        ArgumentNullException.ThrowIfNull(change);
        change(Current);
        Current.Sanitize();
        dirty = true;
        if (disposed)
        {
            return;
        }

        if (timer is null)
        {
            timer = time.CreateTimer(_ => ui.Post(OnTimer), null, SaveDelay, Timeout.InfiniteTimeSpan);
        }
        else
        {
            timer.Change(SaveDelay, Timeout.InfiniteTimeSpan);
        }
    }

    /// <summary>Writes any pending change now and waits for it. Call on shutdown.</summary>
    public void Flush()
    {
        timer?.Change(Timeout.InfiniteTimeSpan, Timeout.InfiniteTimeSpan);
        try
        {
            writeChain.Wait(TimeSpan.FromSeconds(10));
        }
        catch (Exception e) when (e is AggregateException or ObjectDisposedException)
        {
            // Earlier failures were already reported by the write itself.
        }

        if (!dirty)
        {
            return;
        }

        dirty = false;
        string? json = Serialize();
        if (json is null)
        {
            return;
        }

        bool ok = Write(json);
        Report(ok);
    }

    public bool IsPinned(SettingId id) => Current.Pins.Contains(new PinnedSetting(id.Owner, id.Key));

    public void SetPinned(SettingId id, bool pinned)
    {
        var pin = new PinnedSetting(id.Owner, id.Key);
        if (Current.Pins.Contains(pin) == pinned)
        {
            return;
        }

        Update(a =>
        {
            if (pinned)
            {
                a.Pins.Add(pin);
            }
            else
            {
                a.Pins.Remove(pin);
            }
        });
    }

    public void Dispose()
    {
        disposed = true;
        timer?.Dispose();
        timer = null;
    }

    private static AppSettings Parse(string text)
    {
        using JsonDocument doc = JsonDocument.Parse(text, new JsonDocumentOptions { MaxDepth = SchemaParser.MaxDepth });
        JsonElement root = doc.RootElement;
        if (root.ValueKind != JsonValueKind.Object)
        {
            throw new JsonException("The top level is not an object.");
        }

        try
        {
            return root.Deserialize(StorageJsonContext.Default.AppSettings) ?? new AppSettings();
        }
        catch (JsonException)
        {
            return ParseFieldByField(root);
        }
    }

    /// <summary>A wrong-typed field costs only that field: every other key is still loaded.</summary>
    private static AppSettings ParseFieldByField(JsonElement root)
    {
        var result = new AppSettings();
        foreach (JsonProperty p in root.EnumerateObject())
        {
            AppSettings? one;
            try
            {
                string single = "{" + JsonSerializer.Serialize(p.Name, StorageJsonContext.Default.String) + ":" + p.Value.GetRawText() + "}";
                one = JsonSerializer.Deserialize(single, StorageJsonContext.Default.AppSettings);
            }
            catch (JsonException)
            {
                continue;
            }

            if (one is null)
            {
                continue;
            }

            switch (p.Name)
            {
                case "version": result.Version = one.Version; break;
                case "window": result.Window = one.Window; break;
                case "sidePanelWidth": result.SidePanelWidth = one.SidePanelWidth; break;
                case "sidePanelOpen": result.SidePanelOpen = one.SidePanelOpen; break;
                case "sectionOrder": result.SectionOrder = one.SectionOrder; break;
                case "sectionExpanded": result.SectionExpanded = one.SectionExpanded; break;
                case "pins": result.Pins = one.Pins; break;
                case "display": result.Display = one.Display; break;
                case "firstRunCompleted": result.FirstRunCompleted = one.FirstRunCompleted; break;
                case "tipsSeen": result.TipsSeen = one.TipsSeen; break;
                default:
                    if (one.Extra is { } extra)
                    {
                        result.Extra ??= [];
                        foreach (KeyValuePair<string, JsonElement> kv in extra)
                        {
                            result.Extra[kv.Key] = kv.Value;
                        }
                    }

                    break;
            }
        }

        return result;
    }

    private void OnTimer()
    {
        if (disposed || !dirty)
        {
            return;
        }

        dirty = false;
        string? json = Serialize();
        if (json is null)
        {
            return;
        }

        writeChain = writeChain.ContinueWith(
            _ =>
            {
                bool ok = Write(json);
                ui.Post(() => Report(ok));
            },
            CancellationToken.None,
            TaskContinuationOptions.None,
            TaskScheduler.Default);
    }

    private string? Serialize()
    {
        try
        {
            return JsonSerializer.Serialize(Current, StorageJsonContext.Default.AppSettings);
        }
        catch (Exception e) when (e is JsonException or ArgumentException or InvalidOperationException)
        {
            log($"shell.json could not be serialised: {e.Message}");
            return null;
        }
    }

    /// <summary>Writes the file. Never throws. Runs on the thread pool (or the caller's thread in <see cref="Flush"/>).</summary>
    private bool Write(string json)
    {
        Interlocked.Increment(ref writeAttempts);
        try
        {
            AtomicFile.WriteAllText(paths.ShellJson, json);
            return true;
        }
        catch (Exception e)
        {
            log($"shell.json could not be saved: {e.Message}");
            return false;
        }
    }

    private void Report(bool ok)
    {
        if (ok)
        {
            failing = false;
            return;
        }

        if (failing)
        {
            return;
        }

        failing = true;
        try
        {
            SaveFailed?.Invoke(SaveFailedMessage);
        }
        catch (Exception e)
        {
            log($"SaveFailed handler threw: {e.Message}");
        }
    }
}
