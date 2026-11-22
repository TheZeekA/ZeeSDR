// SPDX-License-Identifier: GPL-3.0-or-later
using System.Net.Http;

namespace ZeeSDR.Shell.Satellites;

/// <summary>
/// The fixed rules of the optional "Update satellite data" fetch (plan D1, D2). One allow-listed host, https only, three fixed
/// group names that never come from user text, no redirects, no cookies, no credentials, short timeout, hard size cap.
/// This and <see cref="TleUpdater"/> are the only code in the shell that uses the network for satellite data.
/// </summary>
public static class UpdatePolicy
{
    public const string Host = "celestrak.org";

    /// <summary>The generic, fixed User-Agent; the only custom header.</summary>
    public const string UserAgent = "ZeeSDR";

    /// <summary>The three requests of one update, in order: the ISS, amateur satellites, weather satellites.</summary>
    public static IReadOnlyList<string> Groups { get; } = ["STATIONS", "AMATEUR", "WEATHER"];

    /// <summary>CelesTrak refreshes every 2 hours; one update per this long, and none while the cache is younger.</summary>
    public static readonly TimeSpan MinInterval = TimeSpan.FromHours(2);

    /// <summary>After a failure that never reached the site (no network, timeout, certificate) a retry is allowed after this long.</summary>
    public static readonly TimeSpan RetryAfterNetworkFailure = TimeSpan.FromMinutes(1);

    /// <summary>The longest one request may take (headers and body).</summary>
    public static readonly TimeSpan RequestTimeout = TimeSpan.FromSeconds(10);

    /// <summary>The most bytes read from one reply.</summary>
    public const int MaxBodyBytes = 256 * 1024;

    /// <summary>The URL of one group, built only from a fixed name.</summary>
    public static Uri UrlFor(string group)
    {
        if (!Groups.Contains(group, StringComparer.Ordinal))
        {
            throw new ArgumentException("Not a known group.", nameof(group));
        }

        return new Uri($"https://{Host}/NORAD/elements/gp.php?GROUP={group}&FORMAT=TLE");
    }

    /// <summary>True only for https on the allow-listed host's own port, with no user info.</summary>
    public static bool IsAllowed(Uri? uri) =>
        uri is { IsAbsoluteUri: true } && uri.Scheme == Uri.UriSchemeHttps && string.Equals(uri.Host, Host, StringComparison.Ordinal)
        && uri.Port == 443 && string.IsNullOrEmpty(uri.UserInfo);

    /// <summary>The production handler: Windows' own TLS and proxy settings, no redirects, no cookies, no credentials.</summary>
    public static HttpMessageHandler CreateHandler() => new SocketsHttpHandler
    {
        AllowAutoRedirect = false,
        UseCookies = false,
        Credentials = null,
        PreAuthenticate = false,
        MaxResponseHeadersLength = 16,
        ConnectTimeout = RequestTimeout,
        PooledConnectionLifetime = TimeSpan.FromMinutes(1),
        AutomaticDecompression = System.Net.DecompressionMethods.None,
    };
}
