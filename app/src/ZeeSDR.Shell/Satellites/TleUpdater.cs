// SPDX-License-Identifier: GPL-3.0-or-later
using System.Net;
using System.Net.Http;
using System.Security.Authentication;
using System.Text;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.Satellites;

/// <summary>What an update attempt did.</summary>
public enum UpdateOutcome
{
    /// <summary>New data was saved.</summary>
    Updated,

    /// <summary>The saved data is under 2 hours old; nothing was requested.</summary>
    AlreadyUpToDate,

    /// <summary>The user chose Cancel; nothing was requested.</summary>
    Cancelled,

    /// <summary>An attempt was made recently; nothing was requested.</summary>
    TooSoon,

    /// <summary>Something went wrong; see <see cref="UpdateFailure"/>. The data in use is unchanged.</summary>
    Failed,
}

/// <summary>Why an update failed.</summary>
public enum UpdateFailure
{
    None,
    NoNetwork,
    Timeout,
    Certificate,
    ServerRefused,
    Unexpected,
    TooLarge,
    NoUsableData,
    SaveFailed,
}

/// <summary>The result of <see cref="TleUpdater.UpdateAsync"/>. <see cref="Accepted"/> counts catalog satellites saved.</summary>
public sealed record UpdateResult(UpdateOutcome Outcome, UpdateFailure Failure, int Accepted = 0, bool AfterFirstRequest = false);

/// <summary>
/// The opt-in fetch of fresh orbit data (plan D1, D2, Task 6). It runs only when <see cref="UpdateAsync"/> is called, which only the
/// confirmed button press does: never at startup, never on a timer. It asks celestrak.org three times at most, in order, stops
/// at the first failure, never retries, and keeps only the catalog's satellites. Any failure leaves the bundled or earlier data in
/// use. The request carries no location, no identifier and no header but a fixed User-Agent. The cache file is written atomically.
/// </summary>
public sealed class TleUpdater
{
    private readonly HttpMessageHandler handler;
    private readonly string cachePath;
    private readonly Func<IReadOnlySet<int>> wanted;
    private readonly TimeProvider time;
    private readonly Action<string> log;
    private readonly object gate = new();
    private DateTimeOffset? notBefore;
    private bool running;
    private bool lastWasUpdate;

    /// <param name="handler">The HTTP handler (a fake in tests; <see cref="UpdatePolicy.CreateHandler"/> in the app). Not disposed here.</param>
    /// <param name="cachePath">The user's cache file.</param>
    /// <param name="wantedNorads">The catalog's NORAD numbers: the only records kept.</param>
    public TleUpdater(HttpMessageHandler handler, string cachePath, Func<IReadOnlySet<int>> wantedNorads, TimeProvider time, Action<string> log)
    {
        this.handler = handler ?? throw new ArgumentNullException(nameof(handler));
        this.cachePath = !string.IsNullOrWhiteSpace(cachePath) ? cachePath : throw new ArgumentException("A cache path is needed.", nameof(cachePath));
        wanted = wantedNorads ?? throw new ArgumentNullException(nameof(wantedNorads));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        this.log = log ?? throw new ArgumentNullException(nameof(log));
        notBefore = ReadHold();
    }

    /// <summary>
    /// Optional second check: the filtered text is offered to the engine's parser (<c>Satellite Predictor.load</c>) and must be accepted
    /// before it is saved. Null skips it (the shell has already validated the text itself).
    /// </summary>
    public Func<string, CancellationToken, Task<bool>>? TrialLoad { get; set; }

    /// <summary>
    /// Shows <paramref name="confirm"/> with the plain network note first (every press); Cancel makes no request at all. The
    /// note is a help-pack text, passed to the callback, which answers true for "Update".
    /// </summary>
    public async Task<UpdateResult> UpdateWithConfirmationAsync(Func<string, Task<bool>> confirm, HelpPack help, CancellationToken ct = default)
    {
        ArgumentNullException.ThrowIfNull(confirm);
        ArgumentNullException.ThrowIfNull(help);
        if (!await confirm(help.Text(HelpKeys.SatellitesUpdateNote)).ConfigureAwait(false))
        {
            return new UpdateResult(UpdateOutcome.Cancelled, UpdateFailure.None);
        }

        if (ct.IsCancellationRequested)
        {
            return new UpdateResult(UpdateOutcome.Cancelled, UpdateFailure.None);
        }

        return await UpdateAsync(ct).ConfigureAwait(false);
    }

    /// <summary>Runs one update (up to three requests). Never throws for network or content problems.</summary>
    public async Task<UpdateResult> UpdateAsync(CancellationToken ct = default)
    {
        DateTimeOffset now = time.GetUtcNow();
        lock (gate)
        {
            if (notBefore is { } stale && stale - now > UpdatePolicy.MinInterval)
            {
                notBefore = null; // the clock was set back: a hold is never longer than two hours
            }

            if (!running && lastWasUpdate && notBefore is { } done && now < done)
            {
                return new UpdateResult(UpdateOutcome.AlreadyUpToDate, UpdateFailure.None);
            }

            if (running || (notBefore is { } nb && now < nb))
            {
                return new UpdateResult(UpdateOutcome.TooSoon, UpdateFailure.None);
            }

            if (CacheAge(now) is { } age && age >= TimeSpan.Zero && age < UpdatePolicy.MinInterval) // a cache from the future is no cooldown
            {
                return new UpdateResult(UpdateOutcome.AlreadyUpToDate, UpdateFailure.None);
            }

            running = true;
        }

        try
        {
            UpdateResult result = await RunAsync(ct).ConfigureAwait(false);
            lock (gate)
            {
                // Two hours after a success, after the server answered badly, and after any failure once a request has been made
                // in this run; only a failure of the very first request that never reached the site may retry after a minute.
                bool longHold = result.Outcome == UpdateOutcome.Updated || result.AfterFirstRequest
                    || result.Failure is UpdateFailure.ServerRefused or UpdateFailure.Unexpected or UpdateFailure.TooLarge;
                TimeSpan hold = longHold ? UpdatePolicy.MinInterval : UpdatePolicy.RetryAfterNetworkFailure;
                notBefore = time.GetUtcNow() + hold;
                lastWasUpdate = result.Outcome == UpdateOutcome.Updated;
                if (longHold && result.Outcome != UpdateOutcome.Updated)
                {
                    WriteHold(notBefore.Value); // survives a restart; a success is covered by the cache file's age
                }
            }

            return result;
        }
        finally
        {
            lock (gate)
            {
                running = false;
            }
        }
    }

    private string HoldPath => cachePath + ".hold";

    private DateTimeOffset? ReadHold()
    {
        try
        {
            string? text = AtomicFile.ReadAllTextBounded(HoldPath, 64);
            DateTimeOffset now = time.GetUtcNow();
            return text is not null && DateTimeOffset.TryParse(text.Trim(), System.Globalization.CultureInfo.InvariantCulture, System.Globalization.DateTimeStyles.RoundtripKind, out DateTimeOffset d)
                && d > now && d - now <= UpdatePolicy.MinInterval ? d : null; // a past or absurdly distant time is ignored
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException)
        {
            return null;
        }
    }

    private void WriteHold(DateTimeOffset until)
    {
        try
        {
            AtomicFile.WriteAllText(HoldPath, until.UtcDateTime.ToString("O", System.Globalization.CultureInfo.InvariantCulture));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log("Satellite data update: the wait time could not be saved.");
        }
    }

    private TimeSpan? CacheAge(DateTimeOffset now)
    {
        try
        {
            return File.Exists(cachePath) ? now - new DateTimeOffset(File.GetLastWriteTimeUtc(cachePath), TimeSpan.Zero) : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    private async Task<UpdateResult> RunAsync(CancellationToken ct)
    {
        var downloaded = new List<TleRecord>();
        using var client = new HttpClient(handler, disposeHandler: false) { Timeout = Timeout.InfiniteTimeSpan };
        int made = 0;
        foreach (string group in UpdatePolicy.Groups)
        {
            (string? text, UpdateFailure failure) = await FetchAsync(client, group, ct).ConfigureAwait(false);
            made++;
            if (text is null)
            {
                log($"Satellite data update stopped: {failure}.");
                return ct.IsCancellationRequested ? new UpdateResult(UpdateOutcome.Cancelled, UpdateFailure.None) : new UpdateResult(UpdateOutcome.Failed, failure, 0, made > 1);
            }

            downloaded.AddRange(TleText.Parse(text, out _, time.GetUtcNow()));
        }

        IReadOnlySet<int> keep = wanted();
        List<TleRecord> filtered = downloaded.Where(r => keep.Contains(r.Norad)).GroupBy(r => r.Norad).Select(g => g.OrderByDescending(r => r.EpochUtc).First()).ToList();
        if (filtered.Count == 0)
        {
            log("Satellite data update: the download had no usable satellites.");
            return new UpdateResult(UpdateOutcome.Failed, UpdateFailure.NoUsableData, 0, true);
        }

        // Keep an earlier cached record when it is newer than the download (it never is in practice; cheap to be safe).
        foreach (TleRecord old in TleText.Parse(ReadCache(), out _, time.GetUtcNow()).Where(r => keep.Contains(r.Norad)))
        {
            int i = filtered.FindIndex(r => r.Norad == old.Norad);
            if (i < 0)
            {
                filtered.Add(old);
            }
            else if (old.EpochUtc > filtered[i].EpochUtc)
            {
                filtered[i] = old;
            }
        }

        filtered.Sort((a, b) => a.Norad.CompareTo(b.Norad));
        if (TrialLoad is { } trial)
        {
            bool ok;
            try
            {
                ok = await trial(TleText.Body(filtered), ct).ConfigureAwait(false);
            }
            catch (Exception e) when (e is not OperationCanceledException)
            {
                ok = false;
            }

            if (!ok)
            {
                log("Satellite data update: the engine did not accept the download.");
                return new UpdateResult(UpdateOutcome.Failed, UpdateFailure.NoUsableData, 0, true);
            }
        }

        try
        {
            AtomicFile.WriteAllText(cachePath, TleText.Format(filtered, time.GetUtcNow().UtcDateTime));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log("Satellite data update: the file could not be saved.");
            return new UpdateResult(UpdateOutcome.Failed, UpdateFailure.SaveFailed, 0, true);
        }

        log($"Satellite data updated: {filtered.Count} satellites.");
        return new UpdateResult(UpdateOutcome.Updated, UpdateFailure.None, filtered.Count);
    }

    private string? ReadCache()
    {
        try
        {
            return AtomicFile.ReadAllTextBounded(cachePath, TleText.MaxChars);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException)
        {
            return null;
        }
    }

    private async Task<(string? Text, UpdateFailure Failure)> FetchAsync(HttpClient client, string group, CancellationToken ct)
    {
        Uri url = UpdatePolicy.UrlFor(group);
        if (!UpdatePolicy.IsAllowed(url))
        {
            return (null, UpdateFailure.Unexpected);
        }

        using var timeout = new CancellationTokenSource(UpdatePolicy.RequestTimeout, time);
        using var linked = CancellationTokenSource.CreateLinkedTokenSource(ct, timeout.Token);
        try
        {
            using var request = new HttpRequestMessage(HttpMethod.Get, url);
            request.Headers.UserAgent.ParseAdd(UpdatePolicy.UserAgent);
            using HttpResponseMessage response = await client.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, linked.Token).ConfigureAwait(false);
            if (response.StatusCode != HttpStatusCode.OK)
            {
                return (null, response.StatusCode is HttpStatusCode.Forbidden or HttpStatusCode.TooManyRequests ? UpdateFailure.ServerRefused : UpdateFailure.Unexpected);
            }

            string? mediaType = response.Content.Headers.ContentType?.MediaType;
            if (mediaType is null || !mediaType.StartsWith("text/", StringComparison.OrdinalIgnoreCase))
            {
                return (null, UpdateFailure.Unexpected);
            }

            if (response.Content.Headers.ContentLength is { } declared && declared > UpdatePolicy.MaxBodyBytes)
            {
                return (null, UpdateFailure.TooLarge);
            }

            await using Stream body = await response.Content.ReadAsStreamAsync(linked.Token).ConfigureAwait(false);
            using var ms = new MemoryStream();
            byte[] buffer = new byte[16 * 1024];
            int n;
            while ((n = await body.ReadAsync(buffer, linked.Token).ConfigureAwait(false)) > 0)
            {
                if (ms.Length + n > UpdatePolicy.MaxBodyBytes)
                {
                    return (null, UpdateFailure.TooLarge);
                }

                ms.Write(buffer, 0, n);
            }

            return (new UTF8Encoding(false).GetString(ms.GetBuffer(), 0, (int)ms.Length), UpdateFailure.None);
        }
        catch (OperationCanceledException)
        {
            return (null, ct.IsCancellationRequested ? UpdateFailure.None : UpdateFailure.Timeout);
        }
        catch (HttpRequestException e)
        {
            for (Exception? inner = e; inner is not null; inner = inner.InnerException)
            {
                if (inner is AuthenticationException)
                {
                    return (null, UpdateFailure.Certificate);
                }
            }

            return (null, UpdateFailure.NoNetwork);
        }
        catch (Exception e) when (e is IOException or InvalidOperationException or NotSupportedException or ArgumentException)
        {
            return (null, UpdateFailure.NoNetwork);
        }
    }
}

/// <summary>The plain sentences for an update result (from the help pack).</summary>
public static class UpdateText
{
    /// <summary>
    /// One sentence for <paramref name="result"/>. <paramref name="dataDate"/> is the date of the data in use (for example
    /// "20 Nov 2026"), or null when there is none.
    /// </summary>
    public static string Describe(UpdateResult result, HelpPack help, string? dataDate)
    {
        ArgumentNullException.ThrowIfNull(result);
        ArgumentNullException.ThrowIfNull(help);
        string date = dataDate ?? help.Text(HelpKeys.SatellitesUpdateNoDate);
        switch (result.Outcome)
        {
            case UpdateOutcome.Updated:
                return TextTemplate.Fill(help.Text(HelpKeys.SatellitesUpdateDone), ("n", result.Accepted.ToString(UiFormat.Culture)));
            case UpdateOutcome.AlreadyUpToDate:
                return help.Text(HelpKeys.SatellitesUpdateFresh);
            case UpdateOutcome.TooSoon:
                return help.Text(HelpKeys.SatellitesUpdateTooSoon);
            case UpdateOutcome.Cancelled:
                return "";
        }

        string key = result.Failure switch
        {
            UpdateFailure.Timeout => HelpKeys.SatellitesUpdateTimeout,
            UpdateFailure.Certificate => HelpKeys.SatellitesUpdateCertificate,
            UpdateFailure.ServerRefused => HelpKeys.SatellitesUpdateRefused,
            UpdateFailure.Unexpected => HelpKeys.SatellitesUpdateUnexpected,
            UpdateFailure.TooLarge => HelpKeys.SatellitesUpdateTooLarge,
            UpdateFailure.NoUsableData => HelpKeys.SatellitesUpdateNoUsable,
            UpdateFailure.SaveFailed => HelpKeys.SatellitesUpdateSaveFailed,
            _ => HelpKeys.SatellitesUpdateNoNetwork,
        };
        return TextTemplate.Fill(help.Text(key), ("date", date));
    }
}
