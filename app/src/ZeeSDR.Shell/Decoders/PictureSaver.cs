// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Decoders;

/// <summary>The result of a save: the file, or one plain sentence.</summary>
public sealed record PictureSaveResult(bool Ok, string? Path, string Message);

/// <summary>
/// Saves decoder pictures as PNG files (4b Task 6, 4a P9): in the pictures folder setting or
/// <c>%USERPROFILE%\ZeeSDR Recordings\Pictures</c>, created on first save; names <c>meteor_2026-11-22_14-30_ch2.png</c> and
/// <c>sstv_...</c>; create-new only (a taken name gets <c>_2</c>, <c>_3</c> ... and nothing is overwritten); written to a
/// temporary name and moved into place, so a closed app never leaves half a picture under the real name. A failure is
/// one plain sentence that names the folder. Safe on any thread; the folder is read when it is called.
/// </summary>
public sealed class PictureSaver
{
    private const int MaxNameTries = 99;
    private static readonly TimeSpan StaleAfter = TimeSpan.FromMinutes(10);

    private readonly HelpPack help;
    private readonly Func<string?> folderSetting;
    private readonly Func<DateTime> now;
    private readonly Action<string>? log;

    public PictureSaver(HelpPack help, Func<string?> folderSetting, Func<DateTime>? now = null, Action<string>? log = null)
    {
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        this.folderSetting = folderSetting ?? throw new ArgumentNullException(nameof(folderSetting));
        this.now = now ?? (() => DateTime.Now);
        this.log = log;
    }

    /// <summary>The default pictures folder: <c>%USERPROFILE%\ZeeSDR Recordings\Pictures</c>.</summary>
    public static string DefaultFolder =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "ZeeSDR Recordings", "Pictures");

    /// <summary>The folder pictures go to now: the setting, or the default when it is unset or can't be a folder.</summary>
    public string Folder
    {
        get
        {
            string? f = folderSetting();
            return string.IsNullOrWhiteSpace(f) || FolderPath.Problem(f) is not null ? DefaultFolder : f;
        }
    }

    /// <summary>Writes <paramref name="png"/> as <c>{prefix}_{date}_{label}.png</c>. Never throws.</summary>
    public PictureSaveResult Save(byte[] png, string prefix, string label)
    {
        ArgumentNullException.ThrowIfNull(png);
        string folder = Folder;
        try
        {
            Directory.CreateDirectory(folder);
            SweepStale(folder);
            string stem = Clean(prefix) + "_" + now().ToString("yyyy-MM-dd_HH-mm", CultureInfo.InvariantCulture) + (label.Length > 0 ? "_" + Clean(label) : "");
            string tmp = Path.Combine(folder, stem + "." + Guid.NewGuid().ToString("N")[..8] + ".part");
            try
            {
                using (var fs = new FileStream(tmp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                {
                    fs.Write(png);
                }

                for (int i = 1; i <= MaxNameTries; i++)
                {
                    string target = Path.Combine(folder, stem + (i == 1 ? "" : "_" + i.ToString(CultureInfo.InvariantCulture)) + ".png");
                    try
                    {
                        File.Move(tmp, target, overwrite: false); // create-new only
                        return new PictureSaveResult(true, target, Fill(HelpKeys.DecodersPictureSaved, ("file", Path.GetFileName(target))));
                    }
                    catch (IOException) when (File.Exists(target))
                    {
                        // taken: the next name
                    }
                }

                return Failed(folder);
            }
            finally
            {
                try
                {
                    File.Delete(tmp);
                }
                catch (IOException)
                {
                    // best effort
                }
                catch (UnauthorizedAccessException)
                {
                    // best effort
                }
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException or System.Security.SecurityException)
        {
            log?.Invoke("pictures: could not save (" + e.GetType().Name + ")");
            return Failed(folder);
        }
    }

    /// <summary>Deletes temporary files an earlier run left behind (it was killed mid-write); recent ones may be a write in progress.</summary>
    private void SweepStale(string folder)
    {
        try
        {
            DateTime limit = DateTime.UtcNow - StaleAfter;
            foreach (string f in Directory.EnumerateFiles(folder, "*.part"))
            {
                if (File.GetLastWriteTimeUtc(f) < limit)
                {
                    File.Delete(f);
                }
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log?.Invoke("pictures: could not sweep old temporary files (" + e.GetType().Name + ")");
        }
    }

    private PictureSaveResult Failed(string folder) => new(false, null, Fill(HelpKeys.DecodersPictureFailed, ("folder", folder)));

    private string Fill(string key, params (string Name, string Value)[] tokens)
    {
        string t = help.Text(key);
        foreach ((string n, string v) in tokens)
        {
            t = t.Replace("{" + n + "}", v, StringComparison.Ordinal);
        }

        return t;
    }

    private static string Clean(string s)
    {
        var sb = new System.Text.StringBuilder(s.Length);
        foreach (char c in s)
        {
            sb.Append(char.IsAsciiLetterOrDigit(c) || c is '-' ? c : '_');
        }

        return sb.Length == 0 ? "picture" : sb.ToString();
    }
}
