// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Import;

/// <summary>
/// Applies an <see cref="ImportPlan"/> in a fixed order: the source (stopping the radio first, never restarting it), core
/// and source settings, each demodulator's radio settings (the mode switched to it first), the selected mode (or the user's
/// own mode put back when SDR++ named none or it was refused), audio, the
/// centre frequency, the palette and band-plan files, then the display settings and bookmarks. A failure costs only that
/// item and becomes a report line; nothing is thrown. Runs on the UI thread (engine results come back there); files are
/// written on the thread pool, and never over an existing file.
/// </summary>
public sealed class ImportApplier
{
    private const int MaxFileNameLength = 64;
    private const int MaxSuffix = 1000;
    private const string RadioOwner = SdrppMaps.RadioOwner;
    private const string NoBandPlan = "None";

    private static readonly HashSet<string> ReservedStems = new(StringComparer.OrdinalIgnoreCase)
    {
        "CON", "PRN", "AUX", "NUL",
        "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
    };

    private readonly IEngineClient engine;
    private readonly AppSettingsStore store;
    private readonly BookmarkStore bookmarks;
    private readonly BandPlanCatalog bands;
    private readonly IWaterfall waterfall;
    private readonly AppPaths paths;

    public ImportApplier(IEngineClient e, AppSettingsStore store, BookmarkStore bm, BandPlanCatalog bands, IWaterfall w, AppPaths paths)
    {
        engine = e ?? throw new ArgumentNullException(nameof(e));
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        bookmarks = bm ?? throw new ArgumentNullException(nameof(bm));
        this.bands = bands ?? throw new ArgumentNullException(nameof(bands));
        waterfall = w ?? throw new ArgumentNullException(nameof(w));
        this.paths = paths ?? throw new ArgumentNullException(nameof(paths));
    }

    /// <summary>
    /// Runs on the UI thread after every import. The app sets it to <c>MainViewModel.RefreshAfterImportAsync</c>, which
    /// lists the new palette and band-plan names in the display settings, pushes the display (and a changed band plan) to
    /// the waterfall, and re-reads the source and run state.
    /// </summary>
    public Func<Task>? AfterApply { get; set; }

    /// <summary>For tests: runs after a file's bytes are written and before they are committed; throw to simulate a failed write.</summary>
    internal Action<Stream>? WriteFaultForTests { get; set; }

    /// <summary>
    /// A file name that is safe inside one folder: only <c>[A-Za-z0-9 _.-]</c>, at most 64 characters, no leading or
    /// trailing dots or spaces, <c>_</c> when nothing is left, and a <c>_</c> prefix for a reserved DOS name (<c>NUL</c>,
    /// <c>com1.json</c>, …).
    /// </summary>
    public static string SafeFileName(string name)
    {
        ArgumentNullException.ThrowIfNull(name);
        var sb = new StringBuilder(Math.Min(name.Length, MaxFileNameLength));
        foreach (char c in name)
        {
            if (sb.Length >= MaxFileNameLength)
            {
                break;
            }

            if (c is (>= 'A' and <= 'Z') or (>= 'a' and <= 'z') or (>= '0' and <= '9') or ' ' or '_' or '.' or '-')
            {
                sb.Append(c);
            }
        }

        string s = sb.ToString().Trim('.', ' ');
        if (s.Length == 0)
        {
            return "_";
        }

        int dot = s.IndexOf('.', StringComparison.Ordinal);
        string stem = (dot < 0 ? s : s[..dot]).TrimEnd(' ');
        return ReservedStems.Contains(stem) ? "_" + s : s;
    }

    public async Task<ImportReport> ApplyAsync(ImportPlan p, ImportSelection sel, IProgress<string>? progress)
    {
        ArgumentNullException.ThrowIfNull(p);
        ArgumentNullException.ThrowIfNull(sel);
        var run = new Run();

        // 1. The source: stop the radio first (a source can't change while it runs); it is not restarted.
        if (sel.Source && p.Source is { } source)
        {
            progress?.Report($"Switching to {source}…");
            await SelectSourceAsync(source, run).ConfigureAwait(true);
        }

        // 2. Core and source settings.
        progress?.Report("Applying settings…");
        foreach (ImportOp op in p.Ops)
        {
            bool now = op.Category switch
            {
                ImportCategory.Display => sel.Display && op.Target.Owner == SdrppMaps.CoreOwner,
                ImportCategory.General => sel.Radio,
                ImportCategory.Source => sel.Source,
                _ => false,
            };
            if (now)
            {
                await SetAsync(op, run).ConfigureAwait(true);
            }
        }

        if (sel.Radio)
        {
            // 3. Each demodulator's settings, with the radio switched to that demodulator first.
            // The radio always ends in the demodulator SDR++ had selected or, failing that, in the user's own mode (read
            // first): never in whichever demodulator happened to be applied last. Without the user's mode to go back to,
            // the per-demodulator settings are skipped.
            progress?.Report("Applying radio settings…");
            List<IGrouping<string, ImportOp>> groups = [.. p.Ops.Where(o => o.Category == ImportCategory.Radio && o.Demod is not null).GroupBy(o => o.Demod!)];
            string? userMode = null;
            if (groups.Count > 0)
            {
                EngineResult<string> now = await engine.GetValueJsonAsync(RadioOwner, "mode").ConfigureAwait(true);
                userMode = now.Ok && ModeName(now.Value) is not null ? now.Value : null;
                if (userMode is null)
                {
                    foreach (ImportOp op in groups.SelectMany(g => g))
                    {
                        run.Skip($"Couldn't import {op.From}: ZeeSDR couldn't read the current radio mode to put it back afterwards ({(now.Ok ? "no mode" : Why(now))}).");
                    }

                    groups.Clear();
                }
            }

            bool switched = false;
            foreach (IGrouping<string, ImportOp> group in groups)
            {
                EngineResult m = await engine.SetValueAsync(RadioOwner, "mode", MainViewModel.JsonString(group.Key)).ConfigureAwait(true);
                if (!m.Ok)
                {
                    foreach (ImportOp op in group)
                    {
                        run.Skip($"Couldn't import {op.From}: the radio couldn't switch to {group.Key} ({Why(m)}).");
                    }

                    continue;
                }

                switched = true;
                foreach (ImportOp op in group)
                {
                    await SetAsync(op, run).ConfigureAwait(true);
                }
            }

            // 4. The demodulator SDR++ had selected; otherwise the user's own mode back.
            bool intended = false;
            if (p.RadioMode.Length > 0)
            {
                EngineResult r = await engine.SetValueAsync(RadioOwner, "mode", MainViewModel.JsonString(p.RadioMode)).ConfigureAwait(true);
                Count(r, run, $"the radio mode {p.RadioMode}");
                intended = r.Ok;
            }

            if (!intended && switched && userMode is not null)
            {
                EngineResult back = await engine.SetValueAsync(RadioOwner, "mode", userMode).ConfigureAwait(true);
                if (back.Ok)
                {
                    run.Lines.Add($"The radio mode was put back to {ModeName(userMode)}.");
                }
                else
                {
                    run.Skip($"Couldn't put the radio mode back to {ModeName(userMode)}: {Why(back)}");
                }
            }
        }

        // 5. Audio.
        if (sel.Audio)
        {
            foreach (ImportOp op in p.Ops.Where(o => o.Category == ImportCategory.Audio))
            {
                await SetAsync(op, run).ConfigureAwait(true);
            }
        }

        // 6. The centre frequency.
        if (sel.Radio && p.CenterHz is double hz)
        {
            progress?.Report("Tuning…");
            Count(await engine.TuneVfoAsync(null, hz).ConfigureAwait(true), run, "the frequency");
        }

        // 7. Palettes and band plans, written as new files.
        if (sel.Display && p.Palettes.Count > 0)
        {
            progress?.Report("Adding colour schemes…");
            await ImportPalettesAsync(p, run).ConfigureAwait(true);
        }

        if (sel.BandPlans && p.BandPlans.Count > 0)
        {
            progress?.Report("Adding band plans…");
            await ImportBandPlansAsync(p, run).ConfigureAwait(true);
        }

        // 8. The display settings and the bookmarks.
        if (sel.Display && p.Display is { } patch)
        {
            ApplyDisplay(patch, run);
        }

        if (sel.Bookmarks && p.Bookmarks.Count > 0)
        {
            int count = bookmarks.MergeImported(p.Bookmarks);
            run.Applied += count;
            run.Bookmarks += count;
            run.Lines.Add($"Added {Plural(count, "bookmark")} in {Plural(p.Bookmarks.Count, "list")} (ones you already had were kept).");
        }

        if (AfterApply is { } after)
        {
            try
            {
                await after().ConfigureAwait(true);
            }
#pragma warning disable CA1031 // The import is done; a failed refresh of the window is reported, not thrown.
            catch (Exception e)
#pragma warning restore CA1031
            {
                run.Lines.Add("The window couldn't show everything that was imported: " + e.Message);
            }
        }

        progress?.Report("Done");
        return new ImportReport(run.Applied, run.Skipped, [.. run.Lines])
        {
            Bookmarks = run.Bookmarks,
            ColourSchemes = run.ColourSchemes,
            BandPlans = run.BandPlans,
        };
    }

    internal static string Plural(int n, string what) =>
        n.ToString(CultureInfo.InvariantCulture) + " " + what + (n == 1 ? "" : "s");

    private static string Why(EngineResult r) => string.IsNullOrEmpty(r.Message) ? r.Status.ToString() : r.Message;

    private static string Why<T>(EngineResult<T> r) => string.IsNullOrEmpty(r.Message) ? r.Status.ToString() : r.Message;

    /// <summary>The mode named by a JSON string value (<c>"WFM"</c>), or null when it isn't a non-empty JSON string.</summary>
    private static string? ModeName(string? json)
    {
        if (string.IsNullOrEmpty(json))
        {
            return null;
        }

        try
        {
            using var doc = System.Text.Json.JsonDocument.Parse(json);
            return doc.RootElement.ValueKind == System.Text.Json.JsonValueKind.String && doc.RootElement.GetString() is { Length: > 0 } s ? s : null;
        }
        catch (System.Text.Json.JsonException)
        {
            return null;
        }
    }

    private static void Count(EngineResult r, Run run, string what)
    {
        if (r.Ok)
        {
            run.Applied++;
        }
        else
        {
            run.Skip($"Couldn't import {what}: {Why(r)}");
        }
    }

    /// <summary>
    /// Writes <paramref name="text"/> as a new file in <paramref name="dir"/> named after <paramref name="name"/>. An
    /// existing file is never replaced (<c>Name (2).json</c>, …). Null when the name would leave the folder or every
    /// candidate exists, or the write failed. Thread pool.
    /// </summary>
    private string? WriteNew(string dir, string name, string text)
    {
        string? temp = null;
        try
        {
            string root = ContainedFile.WithSeparator(Path.GetFullPath(dir));
            Directory.CreateDirectory(root);
            string stem = SafeFileName(name);

            // Written in full beside the target first, then renamed into place: a failed write leaves no partial file.
            temp = Path.Combine(root, ".import-" + Guid.NewGuid().ToString("N") + ".tmp");
            using (var fs = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                fs.Write(new UTF8Encoding(false).GetBytes(text));
                WriteFaultForTests?.Invoke(fs);
                fs.Flush(true);
            }

            for (int n = 1; n <= MaxSuffix; n++)
            {
                string file = n == 1 ? stem + ".json" : $"{stem} ({n.ToString(CultureInfo.InvariantCulture)}).json";
                string target = Path.GetFullPath(Path.Combine(root, file));
                if (!ContainedFile.IsInside(root, target))
                {
                    return null;
                }

                try
                {
                    File.Move(temp!, target, overwrite: false);
                    temp = null;
                    return target;
                }
                catch (IOException) when (File.Exists(target) || Directory.Exists(target))
                {
                    // Taken (never replaced): try the next suffix.
                }
            }

            return null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
        {
            return null;
        }
        finally
        {
            if (temp is not null)
            {
                try
                {
                    File.Delete(temp);
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException)
                {
                    // Best effort; the catalog lists only *.json, so a leftover .tmp is ignored.
                }
            }
        }
    }

    private async Task SelectSourceAsync(string source, Run run)
    {
        EngineResult<bool> running = await engine.IsRunningAsync().ConfigureAwait(true);
        if (running.Ok && running.Value)
        {
            EngineResult stop = await engine.StopAsync().ConfigureAwait(true);
            if (!stop.Ok)
            {
                run.Skip($"Couldn't switch to {source}: the radio didn't stop ({Why(stop)}).");
                return;
            }

            run.Lines.Add("The radio was stopped for the import. Press Start when you're ready.");
        }

        Count(await engine.SelectSourceAsync(source).ConfigureAwait(true), run, $"the source {source}");
    }

    private async Task SetAsync(ImportOp op, Run run)
    {
        if (Connections.NetworkOwners.IsNetworkOwner(op.Target.Owner) || op.Target.Key == Connections.LanGuard.Key)
        {
            // Ruling I2: an import never turns on, opens to the network or points a network tool anywhere.
            run.Skip($"Didn't import {op.From}: network connections are only turned on by you, in Connections.");
            return;
        }

        EngineResult r = await engine.SetValueAsync(op.Target.Owner, op.Target.Key, op.JsonValue).ConfigureAwait(true);
        if (r.Ok)
        {
            run.Applied++;
        }
        else
        {
            run.Skip($"Couldn't import {op.From}: {Why(r)}");
        }
    }

    private async Task ImportPalettesAsync(ImportPlan p, Run run)
    {
        foreach ((string name, string json) in p.Palettes)
        {
            if (waterfall.PaletteNames.Contains(name, StringComparer.Ordinal))
            {
                run.Lines.Add($"The colour scheme {name} is already there, so it was kept as it is.");
                continue;
            }

            if (waterfall.ImportPalette(json) < 0)
            {
                run.Skip($"Couldn't add the colour scheme {name}: the display refused it.");
                continue;
            }

            string dir = paths.PalettesDir;
            if (await Task.Run(() => WriteNew(dir, name, json)).ConfigureAwait(true) is null)
            {
                run.Skip($"The colour scheme {name} is shown now, but couldn't be saved for next time.");
                continue;
            }

            run.Applied++;
            run.ColourSchemes++;
            run.Lines.Add($"Added the colour scheme {name}.");
        }
    }

    private async Task ImportBandPlansAsync(ImportPlan p, Run run)
    {
        bool any = false;
        string dir = paths.BandPlansDir;
        foreach ((string name, string json) in p.BandPlans)
        {
            if (string.Equals(bands.RawJson(name), json, StringComparison.Ordinal))
            {
                run.Lines.Add($"The band plan {name} is already there, so it was kept as it is.");
                continue;
            }

            if (await Task.Run(() => WriteNew(dir, name, json)).ConfigureAwait(true) is null)
            {
                run.Skip($"Couldn't save the band plan {name}.");
                continue;
            }

            any = true;
            run.Applied++;
            run.BandPlans++;
            run.Lines.Add($"Added the band plan {name}.");
        }

        if (any)
        {
            // Off the UI thread in the app (up to 32 MiB of reads); the new plans are in place when this resumes.
            await bands.ReloadAsync().ConfigureAwait(true);
        }
    }

    private void ApplyDisplay(DisplayPrefsPatch patch, Run run)
    {
        DisplayPrefs d = store.Current.Display;
        DisplayPrefs next = d;
        if (patch.PaletteName is { } palette && waterfall.PaletteNames.Contains(palette, StringComparer.Ordinal))
        {
            next = next with { Palette = palette };
        }

        if (patch.MinDb is double lo && patch.MaxDb is double hi && double.IsFinite(lo) && double.IsFinite(hi) && lo < hi)
        {
            next = next with { MinDb = lo, MaxDb = hi };
        }

        if (patch.BandPlan is { } plan && (plan == NoBandPlan || bands.Get(plan) is not null))
        {
            next = next with { BandPlan = bands.Get(plan)?.Name ?? plan };
        }
        else if (patch.BandPlan is { } missing)
        {
            run.Lines.Add($"The band plan {missing} wasn't imported, so it wasn't selected. Tick Band plans to import it.");
        }

        if (patch.BandStrip is bool strip)
        {
            next = next with { BandStrip = strip };
        }

        if (next == d)
        {
            return;
        }

        store.Update(a => a.Display = next);
        run.Applied++;
        run.Lines.Add("Applied the waterfall settings.");
    }

    /// <summary>The running totals of one apply.</summary>
    private sealed class Run
    {
        public int Applied { get; set; }

        public int Bookmarks { get; set; }

        public int ColourSchemes { get; set; }

        public int BandPlans { get; set; }

        public int Skipped { get; private set; }

        public List<string> Lines { get; } = [];

        public void Skip(string line)
        {
            Skipped++;
            Lines.Add(line);
        }
    }
}
