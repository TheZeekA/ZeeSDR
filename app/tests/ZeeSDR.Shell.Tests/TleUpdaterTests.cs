// SPDX-License-Identifier: GPL-3.0-or-later
using System.Net;
using System.Net.Http;
using System.Security.Authentication;
using System.Text;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Satellites;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>A scripted HTTP handler. It never touches the network; every request is recorded.</summary>
internal sealed class StubHandler : HttpMessageHandler
{
    private readonly object gate = new();
    private readonly List<HttpRequestMessage> seen = [];

    public Func<HttpRequestMessage, CancellationToken, Task<HttpResponseMessage>> Respond { get; set; } = (_, _) => throw new InvalidOperationException("unscripted");

    public int Calls
    {
        get
        {
            lock (gate)
            {
                return seen.Count;
            }
        }
    }

    public List<Uri> Urls
    {
        get
        {
            lock (gate)
            {
                return seen.Select(r => r.RequestUri!).ToList();
            }
        }
    }

    public List<HttpRequestMessage> Requests
    {
        get
        {
            lock (gate)
            {
                return [.. seen];
            }
        }
    }

    protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
    {
        lock (gate)
        {
            seen.Add(request);
        }

        return Respond(request, cancellationToken);
    }

    public static HttpResponseMessage Text(string body, string type = "text/plain", HttpStatusCode code = HttpStatusCode.OK) =>
        new(code) { Content = new StringContent(body, Encoding.UTF8, type) };
}

[TestClass]
public class TleUpdaterTests
{
    private static readonly DateTimeOffset Start = new(2026, 11, 27, 6, 0, 0, TimeSpan.Zero);
    private static readonly string[] Weather = ["METEOR-M2 3", "METEOR-M2 4"];

    private sealed class Rig
    {
        public Rig(bool script = true)
        {
            Dir = TestPaths.NewTempDir("tleup");
            Cache = Path.Combine(Dir, "tle-cache.txt");
            Time = new FakeTimeProvider(Start);
            Handler = new StubHandler();
            Catalog = SatTestData.Catalog();
            Updater = new TleUpdater(Handler, Cache, () => Catalog.ActiveNorads, Time, Logs.Add);
            if (script)
            {
                Handler.Respond = (req, _) => Task.FromResult(StubHandler.Text(BodyFor(req.RequestUri!)));
            }
        }

        public string Dir { get; }

        public string Cache { get; }

        public FakeTimeProvider Time { get; }

        public StubHandler Handler { get; }

        public SatelliteCatalog Catalog { get; }

        public TleUpdater Updater { get; }

        public List<string> Logs { get; } = [];

        public string[] Temps() => Directory.GetFiles(Dir, "*.tmp-*");
    }

    /// <summary>The group's reply: the bundled records with a newer epoch, plus a satellite the catalog does not list.</summary>
    private static string BodyFor(Uri url)
    {
        TleData bundled = TleSnapshot.Load(Path.Combine(SatTestData.Dir, "tle-snapshot.txt"), Path.Combine(Path.GetTempPath(), "no-such-cache"), _ => { });
        bool weather = url.Query.Contains("WEATHER", StringComparison.Ordinal);
        var sb = new StringBuilder();
        foreach (TleRecord r in bundled.Records.Where(r => Weather.Contains(r.Name) == weather))
        {
            sb.Append(r.Name).Append('\n').Append(SatTestData.WithEpoch(r.Line1, "26330.50000000")).Append('\n').Append(r.Line2).Append('\n');
        }

        string extra1 = SatTestData.WithEpoch("1 99999U 98067A   26330.50000000  .00010099  00000+0  18759-3 0  9990", "26330.50000000");
        string extra2 = "2 99999  51.6319 240.1895 0007379  51.3703 308.7945 15.49538290596182";
        extra2 = extra2[..68] + SatTestData.Checksum(extra2[..68]);
        sb.Append("NOT IN CATALOG\n").Append(extra1).Append('\n').Append(extra2).Append('\n');
        return sb.ToString();
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task OnlyAllowListedUrlsAndFixedGroups()
    {
        var r = new Rig();
        UpdateResult res = await r.Updater.UpdateAsync();
        Assert.AreEqual(UpdateOutcome.Updated, res.Outcome);
        CollectionAssert.AreEqual(UpdatePolicy.Groups.Select(UpdatePolicy.UrlFor).ToList(), r.Handler.Urls);
        CollectionAssert.AreEqual((string[])["STATIONS", "AMATEUR", "WEATHER"], UpdatePolicy.Groups.ToArray());
        Assert.IsTrue(r.Handler.Urls.All(UpdatePolicy.IsAllowed));
        Assert.IsTrue(r.Handler.Urls.All(u => u.Host == "celestrak.org" && u.Scheme == "https"));
        Assert.ThrowsExactly<ArgumentException>(() => UpdatePolicy.UrlFor("../../etc"));
        Assert.IsFalse(UpdatePolicy.IsAllowed(new Uri("http://celestrak.org/NORAD/elements/gp.php")));
        Assert.IsFalse(UpdatePolicy.IsAllowed(new Uri("https://celestrak.com/NORAD/elements/gp.php")));
        Assert.IsFalse(UpdatePolicy.IsAllowed(new Uri("https://celestrak.org.evil.example/x")));
        Assert.IsFalse(UpdatePolicy.IsAllowed(new Uri("https://celestrak.org:8443/x")));
        Assert.IsFalse(UpdatePolicy.IsAllowed(new Uri("https://user@celestrak.org/x")));
        Assert.IsFalse(UpdatePolicy.IsAllowed(null));
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task RedirectIsFailure()
    {
        var r = new Rig(script: false);
        r.Handler.Respond = (_, _) =>
        {
            var resp = new HttpResponseMessage(HttpStatusCode.MovedPermanently);
            resp.Headers.Location = new Uri("https://celestrak.com/other");
            return Task.FromResult(resp);
        };
        UpdateResult res = await r.Updater.UpdateAsync();
        Assert.AreEqual(UpdateOutcome.Failed, res.Outcome);
        Assert.AreEqual(UpdateFailure.Unexpected, res.Failure);
        Assert.AreEqual(1, r.Handler.Calls, "the redirect was not followed and the other requests were not made");
        Assert.IsFalse(File.Exists(r.Cache));

        using HttpMessageHandler real = UpdatePolicy.CreateHandler();
        var sockets = (SocketsHttpHandler)real;
        Assert.IsFalse(sockets.AllowAutoRedirect, "a redirect is a failure");
        Assert.IsFalse(sockets.UseCookies);
        Assert.IsNull(sockets.DefaultProxyCredentials);
        Assert.IsNull(sockets.Credentials);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task NonTextOrNon200IsFailure()
    {
        foreach ((Func<HttpResponseMessage> make, UpdateFailure expected) in new (Func<HttpResponseMessage>, UpdateFailure)[]
        {
            (() => StubHandler.Text("x", "application/octet-stream"), UpdateFailure.Unexpected),
            (() => StubHandler.Text("x", "text/plain", HttpStatusCode.InternalServerError), UpdateFailure.Unexpected),
            (() => StubHandler.Text("x", "text/plain", HttpStatusCode.NotFound), UpdateFailure.Unexpected),
            (() => new HttpResponseMessage(HttpStatusCode.OK) { Content = new ByteArrayContent([1, 2, 3]) }, UpdateFailure.Unexpected),
        })
        {
            var r = new Rig(script: false);
            r.Handler.Respond = (_, _) => Task.FromResult(make());
            UpdateResult res = await r.Updater.UpdateAsync();
            Assert.AreEqual(expected, res.Failure);
            Assert.AreEqual(1, r.Handler.Calls, "stop on the first failure");
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task NetworkAndCertificateProblemsAreNamed()
    {
        var r = new Rig(script: false);
        r.Handler.Respond = (_, _) => throw new HttpRequestException("no such host");
        Assert.AreEqual(UpdateFailure.NoNetwork, (await r.Updater.UpdateAsync()).Failure);
        Assert.AreEqual(1, r.Handler.Calls);

        var c = new Rig(script: false);
        c.Handler.Respond = (_, _) => throw new HttpRequestException("ssl", new AuthenticationException("The remote certificate is invalid"));
        Assert.AreEqual(UpdateFailure.Certificate, (await c.Updater.UpdateAsync()).Failure);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task Http403StopsAllRequests()
    {
        var r = new Rig(script: false);
        r.Handler.Respond = (_, _) => Task.FromResult(StubHandler.Text("denied", "text/plain", HttpStatusCode.Forbidden));
        UpdateResult res = await r.Updater.UpdateAsync();
        Assert.AreEqual(UpdateFailure.ServerRefused, res.Failure);
        Assert.AreEqual(1, r.Handler.Calls);
        StringAssert.Contains(UpdateText.Describe(res, HelpPack.Embedded, "20 Nov 2026"), "asked ZeeSDR to wait; try again in a couple of hours");
        for (int i = 0; i < 20; i++)
        {
            Assert.AreEqual(UpdateOutcome.TooSoon, (await r.Updater.UpdateAsync()).Outcome);
        }

        Assert.AreEqual(1, r.Handler.Calls, "no retry, no second attempt");
        r.Time.Advance(TimeSpan.FromHours(2) + TimeSpan.FromSeconds(1));
        _ = await r.Updater.UpdateAsync();
        Assert.AreEqual(2, r.Handler.Calls, "allowed again after two hours");
    }

    private sealed class EndlessStream : Stream
    {
        public long Served { get; private set; }

        public override bool CanRead => true;

        public override bool CanSeek => false;

        public override bool CanWrite => false;

        public override long Length => throw new NotSupportedException();

        public override long Position { get => throw new NotSupportedException(); set => throw new NotSupportedException(); }

        public override void Flush()
        {
        }

        public override int Read(byte[] buffer, int offset, int count)
        {
            Array.Fill(buffer, (byte)'A', offset, count);
            Served += count;
            return count;
        }

        public override long Seek(long offset, SeekOrigin origin) => throw new NotSupportedException();

        public override void SetLength(long value) => throw new NotSupportedException();

        public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task OversizeBodyAbortsAtCap()
    {
        var r = new Rig(script: false);
        var stream = new EndlessStream();
        r.Handler.Respond = (_, _) =>
        {
            var content = new StreamContent(stream);
            content.Headers.ContentType = new("text/plain");
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) { Content = content });
        };
        UpdateResult res = await r.Updater.UpdateAsync();
        Assert.AreEqual(UpdateFailure.TooLarge, res.Failure);
        Assert.IsTrue(stream.Served <= UpdatePolicy.MaxBodyBytes + 64 * 1024, $"read {stream.Served} bytes");
        Assert.AreEqual(1, r.Handler.Calls);

        var declared = new Rig(script: false);
        declared.Handler.Respond = (_, _) =>
        {
            var content = new ByteArrayContent(new byte[UpdatePolicy.MaxBodyBytes + 1]);
            content.Headers.ContentType = new("text/plain");
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) { Content = content });
        };
        Assert.AreEqual(UpdateFailure.TooLarge, (await declared.Updater.UpdateAsync()).Failure);
    }

    private sealed class DripStream(TaskCompletionSource waiting) : Stream
    {
        private bool first = true;

        public override bool CanRead => true;

        public override bool CanSeek => false;

        public override bool CanWrite => false;

        public override long Length => throw new NotSupportedException();

        public override long Position { get => throw new NotSupportedException(); set => throw new NotSupportedException(); }

        public override void Flush()
        {
        }

        public override int Read(byte[] buffer, int offset, int count) => throw new NotSupportedException();

        public override async ValueTask<int> ReadAsync(Memory<byte> buffer, CancellationToken cancellationToken = default)
        {
            if (first)
            {
                first = false;
                buffer.Span[0] = (byte)'#';
                return 1;
            }

            waiting.TrySetResult();
            await Task.Delay(Timeout.Infinite, cancellationToken).ConfigureAwait(false);
            return 0;
        }

        public override long Seek(long offset, SeekOrigin origin) => throw new NotSupportedException();

        public override void SetLength(long value) => throw new NotSupportedException();

        public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task SlowDripHitsTimeout()
    {
        var r = new Rig(script: false);
        var waiting = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        r.Handler.Respond = (_, _) =>
        {
            var content = new StreamContent(new DripStream(waiting));
            content.Headers.ContentType = new("text/plain");
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) { Content = content });
        };
        Task<UpdateResult> run = r.Updater.UpdateAsync();
        await waiting.Task.WaitAsync(TimeSpan.FromSeconds(20));
        Assert.IsFalse(run.IsCompleted, "still waiting for the next byte");
        r.Time.Advance(TimeSpan.FromSeconds(11)); // virtual time: the 10 s timeout fires
        UpdateResult res = await run.WaitAsync(TimeSpan.FromSeconds(20));
        Assert.AreEqual(UpdateFailure.Timeout, res.Failure);
        Assert.AreEqual(1, r.Handler.Calls);
        Assert.IsFalse(File.Exists(r.Cache));
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task GarbageBodyChangesNothing()
    {
        var r = new Rig(script: false);
        const string Old = "# snapshot 2026-11-20 source celestrak.org\nISS\n" + SatTestData.Iss1 + "\n" + SatTestData.Iss2 + "\n";
        File.WriteAllText(r.Cache, Old);
        File.SetLastWriteTimeUtc(r.Cache, Start.UtcDateTime.AddDays(-2));
        string bad = SatTestData.Iss1.Replace("9993", "9990", StringComparison.Ordinal);
        foreach (string body in new[] { "<html><body>Log in to the wifi</body></html>", "", "garbage\n\u0000\u0001\n1 2 3\n", "ISS\n" + bad + "\n" + SatTestData.Iss2 + "\n" })
        {
            r.Handler.Respond = (_, _) => Task.FromResult(StubHandler.Text(body, "text/html"));
            UpdateResult res = await r.Updater.UpdateAsync();
            Assert.AreEqual(UpdateFailure.NoUsableData, res.Failure);
            Assert.AreEqual(Old, File.ReadAllText(r.Cache), "the cache is untouched");
            r.Time.Advance(TimeSpan.FromHours(3)); // let the next press through
        }

        Assert.IsEmpty(r.Temps());
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task SuccessFiltersToCatalogAndWritesAtomically()
    {
        var r = new Rig();
        UpdateResult res = await r.Updater.UpdateAsync();
        Assert.AreEqual(UpdateOutcome.Updated, res.Outcome);
        Assert.AreEqual(r.Catalog.ActiveNorads.Count, res.Accepted);
        string text = File.ReadAllText(r.Cache);
        StringAssert.StartsWith(text, "# snapshot 2026-11-27 source celestrak.org");
        List<TleRecord> saved = TleText.Parse(text, out int rejected);
        Assert.AreEqual(0, rejected);
        CollectionAssert.AreEquivalent(r.Catalog.ActiveNorads.ToList(), saved.Select(s => s.Norad).ToList());
        Assert.DoesNotContain("99999", text, "only the catalog's satellites are kept");
        Assert.IsTrue(saved.All(s => s.EpochUtc >= new DateTime(2026, 11, 26, 0, 0, 0, DateTimeKind.Utc)));
        Assert.IsEmpty(r.Temps());

        TleData data = TleSnapshot.Load(Path.Combine(SatTestData.Dir, "tle-snapshot.txt"), r.Cache, _ => { });
        Assert.IsTrue(data.CacheUsed);
        Assert.AreEqual(new DateTime(2026, 11, 27), data.SnapshotDateUtc);
        StringAssert.Contains(UpdateText.Describe(res, HelpPack.Embedded, null), "updated");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task PartialWriteNeverVisible()
    {
        var r = new Rig();
        const string Old = "# snapshot 2026-11-20 source celestrak.org\nISS\n" + SatTestData.Iss1 + "\n" + SatTestData.Iss2 + "\n";
        File.WriteAllText(r.Cache, Old);
        File.SetLastWriteTimeUtc(r.Cache, Start.UtcDateTime.AddDays(-2));
        UpdateResult res;
        using (new FileStream(r.Cache, FileMode.Open, FileAccess.Read, FileShare.None)) // the final rename cannot replace a locked file
        {
            res = await r.Updater.UpdateAsync();
        }

        Assert.AreEqual(UpdateFailure.SaveFailed, res.Failure);
        Assert.AreEqual(Old, File.ReadAllText(r.Cache), "readers see the old file, never half of the new one");
        Assert.IsEmpty(r.Temps(), "the temporary file is removed");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task EngineRefusingTheTrialChangesNothing()
    {
        var r = new Rig();
        string? offered = null;
        r.Updater.TrialLoad = (text, _) =>
        {
            offered = text;
            return Task.FromResult(false);
        };
        UpdateResult res = await r.Updater.UpdateAsync();
        Assert.AreEqual(UpdateFailure.NoUsableData, res.Failure);
        Assert.IsFalse(File.Exists(r.Cache));
        Assert.IsNotNull(offered);
        Assert.DoesNotContain("99999", offered);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task AlreadyFreshMakesNoRequest()
    {
        var r = new Rig();
        File.WriteAllText(r.Cache, "# snapshot 2026-11-27 source celestrak.org\n");
        File.SetLastWriteTimeUtc(r.Cache, Start.UtcDateTime.AddMinutes(-30));
        UpdateResult res = await r.Updater.UpdateAsync();
        Assert.AreEqual(UpdateOutcome.AlreadyUpToDate, res.Outcome);
        Assert.AreEqual(0, r.Handler.Calls);
        Assert.AreEqual("Your satellite data is already up to date.", UpdateText.Describe(res, HelpPack.Embedded, null));

        File.SetLastWriteTimeUtc(r.Cache, Start.UtcDateTime.AddHours(-3));
        Assert.AreEqual(UpdateOutcome.Updated, (await r.Updater.UpdateAsync()).Outcome);
        Assert.AreEqual(3, r.Handler.Calls);
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public async Task TwentyPressesMakeAtMostOneUpdate()
    {
        var r = new Rig();
        for (int i = 0; i < 20; i++)
        {
            _ = await r.Updater.UpdateAsync();
        }

        Assert.AreEqual(3, r.Handler.Calls, "one update is three requests, once");

        var concurrent = new Rig();
        UpdateResult[] all = await Task.WhenAll(Enumerable.Range(0, 20).Select(_ => Task.Run(() => concurrent.Updater.UpdateAsync())));
        Assert.AreEqual(3, concurrent.Handler.Calls, "twenty presses at once still make one update");
        Assert.AreEqual(1, all.Count(a => a.Outcome == UpdateOutcome.Updated));
        Assert.AreEqual(19, all.Count(a => a.Outcome is UpdateOutcome.TooSoon or UpdateOutcome.AlreadyUpToDate));
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task CancelMakesNoRequest()
    {
        var r = new Rig();
        string? shown = null;
        UpdateResult res = await r.Updater.UpdateWithConfirmationAsync(note =>
        {
            shown = note;
            return Task.FromResult(false);
        }, HelpPack.Embedded);
        Assert.AreEqual(UpdateOutcome.Cancelled, res.Outcome);
        Assert.AreEqual(0, r.Handler.Calls);
        Assert.AreEqual("Update satellite data connects to celestrak.org, a free public satellite-tracking website, over a secure (HTTPS) connection and downloads a small text file describing where the satellites are. Nothing about you or your location is sent. Like any website, celestrak.org can see your internet address when you connect. This only happens when you press the button. If it fails, ZeeSDR keeps using the data it already has.", shown);

        int asked = 0;
        res = await r.Updater.UpdateWithConfirmationAsync(_ =>
        {
            asked++;
            return Task.FromResult(true);
        }, HelpPack.Embedded);
        Assert.AreEqual(UpdateOutcome.Updated, res.Outcome);
        Assert.AreEqual(1, asked);
        Assert.AreEqual(3, r.Handler.Calls);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task RequestCarriesNoLocationOrIdentifiers()
    {
        var r = new Rig();
        _ = await r.Updater.UpdateAsync();
        Assert.AreEqual(3, r.Handler.Requests.Count);
        foreach (HttpRequestMessage req in r.Handler.Requests)
        {
            Assert.AreEqual(HttpMethod.Get, req.Method);
            Assert.IsNull(req.Content);
            string[] names = req.Headers.Select(h => h.Key).ToArray();
            CollectionAssert.AreEqual((string[])["User-Agent"], names, "no header but the generic User-Agent");
            Assert.AreEqual("ZeeSDR", req.Headers.UserAgent.ToString());
            string[] query = req.RequestUri!.Query.TrimStart('?').Split('&').Select(p => p.Split('=')[0]).ToArray();
            CollectionAssert.AreEqual((string[])["GROUP", "FORMAT"], query);
            Assert.IsEmpty(req.RequestUri.UserInfo);
            Assert.IsEmpty(req.RequestUri.Fragment);
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void NothingRunsAtStartup()
    {
        var r = new Rig();
        _ = TleSnapshot.Load(Path.Combine(SatTestData.Dir, "tle-snapshot.txt"), r.Cache, _ => { });
        _ = SatTestData.Catalog();
        Assert.AreEqual(0, r.Handler.Calls, "building the updater and loading data sends nothing");

        // The only shell code that uses the network is the updater and its policy.
        string src = Path.Combine(TestPaths.RepoRoot, "app", "src");
        var users = new List<string>();
        foreach (string file in Directory.EnumerateFiles(src, "*.cs", SearchOption.AllDirectories))
        {
            string rel = Path.GetRelativePath(src, file);
            if (rel.Contains($"{Path.DirectorySeparatorChar}obj{Path.DirectorySeparatorChar}", StringComparison.Ordinal)
                || rel.Contains($"{Path.DirectorySeparatorChar}bin{Path.DirectorySeparatorChar}", StringComparison.Ordinal))
            {
                continue;
            }

            string text = File.ReadAllText(file);
            if (text.Contains("new HttpClient", StringComparison.Ordinal) || text.Contains("SocketsHttpHandler", StringComparison.Ordinal) || text.Contains("WebClient", StringComparison.Ordinal))
            {
                users.Add(Path.GetFileName(file));
            }
        }

        CollectionAssert.AreEquivalent((string[])["TleUpdater.cs", "UpdatePolicy.cs"], users.Where(u => u != "ShellComposition.cs").ToArray(), "who creates HTTP clients: " + string.Join(", ", users));
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void FailureSentencesNameTheDataInUse()
    {
        HelpPack help = HelpPack.Embedded;
        Assert.AreEqual("Couldn't reach the satellite data site. ZeeSDR is using the data from 20 Nov 2026.",
            UpdateText.Describe(new UpdateResult(UpdateOutcome.Failed, UpdateFailure.NoNetwork), help, "20 Nov 2026"));
        foreach (UpdateFailure f in Enum.GetValues<UpdateFailure>().Where(f => f != UpdateFailure.None))
        {
            string s = UpdateText.Describe(new UpdateResult(UpdateOutcome.Failed, f), help, "20 Nov 2026");
            StringAssert.Contains(s, "20 Nov 2026", f.ToString());
            Assert.IsFalse(s.Contains('{', StringComparison.Ordinal));
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task CacheFromTheFutureIsNoCooldown()
    {
        var r = new Rig();
        File.WriteAllText(r.Cache, "# snapshot 2026-11-27 source celestrak.org\n");
        File.SetLastWriteTimeUtc(r.Cache, Start.UtcDateTime.AddHours(3)); // the file time is ahead of the clock
        Assert.AreEqual(UpdateOutcome.Updated, (await r.Updater.UpdateAsync()).Outcome);
        Assert.AreEqual(3, r.Handler.Calls);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task RefusalHoldSurvivesARestart()
    {
        var r = new Rig(script: false);
        r.Handler.Respond = (_, _) => Task.FromResult(StubHandler.Text("denied", "text/plain", HttpStatusCode.TooManyRequests));
        Assert.AreEqual(UpdateFailure.ServerRefused, (await r.Updater.UpdateAsync()).Failure);
        Assert.IsTrue(File.Exists(r.Cache + ".hold"), "the next allowed time is saved");

        var again = new TleUpdater(r.Handler, r.Cache, () => r.Catalog.ActiveNorads, r.Time, _ => { }); // a new process
        for (int i = 0; i < 5; i++)
        {
            Assert.AreEqual(UpdateOutcome.TooSoon, (await again.UpdateAsync()).Outcome);
        }

        Assert.AreEqual(1, r.Handler.Calls, "a restart does not bypass the two-hour hold");
        r.Time.Advance(TimeSpan.FromHours(2) + TimeSpan.FromSeconds(1));
        var later = new TleUpdater(r.Handler, r.Cache, () => r.Catalog.ActiveNorads, r.Time, _ => { });
        _ = await later.UpdateAsync();
        Assert.AreEqual(2, r.Handler.Calls, "allowed again after two hours");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task AbsurdSavedHoldIsIgnored()
    {
        var r = new Rig();
        File.WriteAllText(r.Cache + ".hold", Start.AddHours(10).UtcDateTime.ToString("O", System.Globalization.CultureInfo.InvariantCulture));
        var u = new TleUpdater(r.Handler, r.Cache, () => r.Catalog.ActiveNorads, r.Time, _ => { });
        Assert.AreEqual(UpdateOutcome.Updated, (await u.UpdateAsync()).Outcome, "a hold longer than two hours can only come from a changed clock");
        File.WriteAllText(r.Cache + ".hold", "not a time");
        File.Delete(r.Cache);
        r.Time.Advance(TimeSpan.FromHours(3));
        Assert.AreEqual(UpdateOutcome.Updated, (await new TleUpdater(r.Handler, r.Cache, () => r.Catalog.ActiveNorads, r.Time, _ => { }).UpdateAsync()).Outcome);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task FailureAfterTheFirstRequestHoldsTwoHours()
    {
        var r = new Rig(script: false);
        int n = 0;
        r.Handler.Respond = (req, _) => ++n == 1 ? Task.FromResult(StubHandler.Text(BodyFor(req.RequestUri!))) : throw new HttpRequestException("gone");
        UpdateResult res = await r.Updater.UpdateAsync();
        Assert.AreEqual(UpdateFailure.NoNetwork, res.Failure);
        Assert.IsTrue(res.AfterFirstRequest);
        Assert.AreEqual(2, r.Handler.Calls);
        r.Time.Advance(TimeSpan.FromMinutes(5));
        Assert.AreEqual(UpdateOutcome.TooSoon, (await r.Updater.UpdateAsync()).Outcome, "not the one-minute retry");
        r.Time.Advance(TimeSpan.FromMinutes(116));
        _ = await r.Updater.UpdateAsync();
        Assert.AreEqual(3, r.Handler.Calls);

        var first = new Rig(script: false);
        first.Handler.Respond = (_, _) => throw new HttpRequestException("no network");
        Assert.IsFalse((await first.Updater.UpdateAsync()).AfterFirstRequest);
        first.Time.Advance(TimeSpan.FromSeconds(61));
        _ = await first.Updater.UpdateAsync();
        Assert.AreEqual(2, first.Handler.Calls, "a first request that never reached the site may retry after a minute");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task FutureDatedDownloadIsIgnored()
    {
        var r = new Rig(script: false);
        r.Handler.Respond = (req, _) =>
        {
            TleData d = TleSnapshot.Load(Path.Combine(SatTestData.Dir, "tle-snapshot.txt"), Path.Combine(r.Dir, "none"), _ => { });
            string body = string.Concat(d.Records.Select(x => x.Name + "\n" + SatTestData.WithEpoch(x.Line1, "26335.50000000") + "\n" + x.Line2 + "\n")); // 8 days ahead
            return Task.FromResult(StubHandler.Text(body));
        };
        Assert.AreEqual(UpdateFailure.NoUsableData, (await r.Updater.UpdateAsync()).Failure);
        Assert.IsFalse(File.Exists(r.Cache));
    }
}