// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.RegularExpressions;
using ZeeSDR.Shell.Help;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>
/// The sentences view models and appliers show come from the help pack (<see cref="ShellText"/>), never from literals
/// in code, so another language and the pseudo-locale reach them too.
/// </summary>
[TestClass]
public sealed partial class ShellTextTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void GetAndFillReadThePack()
    {
        Assert.AreEqual("The radio engine is busy…", ShellText.Get(HelpKeys.MsgEngineBusy));
        Assert.AreEqual("Switching to RTL-SDR…", ShellText.Fill(HelpKeys.MsgSwitchingTo, ("name", "RTL-SDR")));
        Assert.AreEqual("a, b and c", ShellText.Fill(HelpKeys.JoinAnd, ("list", "a, b"), ("last", "c")));
        Assert.Throws<KeyNotFoundException>(() => ShellText.Get("msg.noSuchKey"));
    }

    [GeneratedRegex(@"(?:Warn|Failed|FailedAfter|PostMessage|SetSticky|Skip|Report|NotificationAction|BookmarkFileException|Lines\.Add)\(\s*\$?""")]
    private static partial Regex SentenceCall();

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void ShellCodeHasNoLiteralSentencesInMessages()
    {
        string src = Path.Combine(TestPaths.RepoRoot, "app", "src", "ZeeSDR.Shell");
        var hits = new List<string>();
        foreach (string file in Directory.EnumerateFiles(src, "*.cs", SearchOption.AllDirectories))
        {
            if (file.Contains($"{Path.DirectorySeparatorChar}obj{Path.DirectorySeparatorChar}", StringComparison.Ordinal)
                || file.Contains($"{Path.DirectorySeparatorChar}bin{Path.DirectorySeparatorChar}", StringComparison.Ordinal))
            {
                continue;
            }

            string[] lines = File.ReadAllLines(file);
            for (int i = 0; i < lines.Length; i++)
            {
                string trimmed = lines[i].TrimStart();
                if (trimmed.StartsWith("//", StringComparison.Ordinal) || trimmed.StartsWith("///", StringComparison.Ordinal))
                {
                    continue;
                }

                if (SentenceCall().IsMatch(lines[i]))
                {
                    hits.Add($"{Path.GetRelativePath(src, file)}({i + 1}): {trimmed}");
                }
            }
        }

        Assert.IsEmpty(hits, "a user-facing sentence is written in code; put it in the help pack (ShellText):\n" + string.Join("\n", hits));
    }
}
