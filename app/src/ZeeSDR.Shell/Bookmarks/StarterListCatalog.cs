// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.Bookmarks;

/// <summary>A ready-made channel list ZeeSDR offers (P4): its file id, title, description, regions and the list itself.</summary>
public sealed record StarterList(string Id, string Title, string Description, IReadOnlyList<string> Regions, BookmarkList List);

/// <summary>
/// The starter lists shipped in <c>&lt;exe&gt;\stationlists\</c> (ZeeSDR list files, one list each). They are offered,
/// never added on their own. The files are untrusted: at most 32 files, each read with the import limits; links
/// (reparse points) and bad files are skipped with a log line.
/// </summary>
public sealed class StarterListCatalog
{
    private const int MaxFiles = 32;

    private readonly IReadOnlyList<StarterList> lists;

    public StarterListCatalog(IReadOnlyList<StarterList> lists)
    {
        ArgumentNullException.ThrowIfNull(lists);
        this.lists = [.. lists.Where(l => l is not null)];
    }

    public static StarterListCatalog Empty { get; } = new([]);

    /// <summary>Every starter list, by title.</summary>
    public IReadOnlyList<StarterList> All => [.. lists.OrderBy(l => l.Title, StringComparer.OrdinalIgnoreCase)];

    /// <summary>Reads <paramref name="dir"/> on the thread pool. A missing folder gives an empty catalog.</summary>
    public static Task<StarterListCatalog> LoadAsync(string dir, Action<string> log)
    {
        ArgumentNullException.ThrowIfNull(dir);
        ArgumentNullException.ThrowIfNull(log);
        return Task.Run(() => Load(dir, log, File.GetAttributes));
    }

    /// <summary>The lists tagged with <paramref name="region"/> first (by title), then the rest (by title).</summary>
    public IReadOnlyList<StarterList> For(string region)
    {
        bool Tagged(StarterList s) => s.Regions.Contains(region ?? "", StringComparer.OrdinalIgnoreCase);
        return
        [
            .. lists.Where(Tagged).OrderBy(l => l.Title, StringComparer.OrdinalIgnoreCase),
            .. lists.Where(l => !Tagged(l)).OrderBy(l => l.Title, StringComparer.OrdinalIgnoreCase),
        ];
    }

    /// <summary>Reads <paramref name="dir"/> now. <paramref name="attributes"/> reads a file's attributes (tests stand in a link).</summary>
    internal static StarterListCatalog Load(string dir, Action<string> log, Func<string, FileAttributes> attributes)
    {
        var found = new List<StarterList>();
        string[] files;
        try
        {
            if (!Directory.Exists(dir))
            {
                return Empty;
            }

            files = [.. Directory.EnumerateFiles(dir, "*.json", SearchOption.TopDirectoryOnly).Order(StringComparer.OrdinalIgnoreCase).Take(MaxFiles + 1)];
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or System.Security.SecurityException)
        {
            log($"starter lists: the folder couldn't be read ({e.GetType().Name}).");
            return Empty;
        }

        if (files.Length > MaxFiles)
        {
            log($"starter lists: more than {MaxFiles} files; the rest were skipped.");
            files = files[..MaxFiles];
        }

        foreach (string path in files)
        {
            string name = Path.GetFileName(path);
            try
            {
                if ((attributes(path) & FileAttributes.ReparsePoint) != 0)
                {
                    log($"starter lists: skipped a link: {name}");
                    continue;
                }

                if (new FileInfo(path).Length > BookmarkFiles.MaxFileBytes)
                {
                    log($"starter lists: {name} is too large and was skipped.");
                    continue;
                }

                string? text = AtomicFile.ReadAllTextBounded(path, BookmarkFiles.MaxFileBytes);
                if (text is null)
                {
                    continue;
                }

                ZeeSdrListFile file = ZeeSdrListFormat.Parse(text, Path.GetFileNameWithoutExtension(path));
                ZeeSdrListEntry? entry = file.Entries.FirstOrDefault(e => e.List.Bookmarks.Count > 0);
                if (entry is null)
                {
                    log($"starter lists: {name} has no bookmarks and was skipped.");
                    continue;
                }

                found.Add(new StarterList(Path.GetFileNameWithoutExtension(path), entry.List.Name, entry.Description ?? "", entry.Regions, entry.List));
            }
#pragma warning disable CA1031 // An untrusted file: whatever is wrong with it costs only that file.
            catch (Exception e)
#pragma warning restore CA1031
            {
                log($"starter lists: {name} was skipped ({e.GetType().Name}).");
            }
        }

        return new StarterListCatalog(found);
    }
}
