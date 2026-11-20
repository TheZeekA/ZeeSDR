// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class SchemaParserTests
{
    internal static string FixturePath => Path.Combine(AppContext.BaseDirectory, "Fixtures", "schema-v3.json");

    internal static (IReadOnlyList<string> Owners, Dictionary<string, string> Schemas) LoadFixture()
    {
        using var doc = JsonDocument.Parse(File.ReadAllBytes(FixturePath));
        var owners = doc.RootElement.GetProperty("owners").EnumerateArray().Select(e => e.GetString()!).ToList();
        var schemas = new Dictionary<string, string>();
        foreach (JsonProperty p in doc.RootElement.GetProperty("schemas").EnumerateObject())
        {
            schemas[p.Name] = p.Value.GetRawText();
        }

        return (owners, schemas);
    }

    private static SettingDescriptor Find(ParsedSchema s, string key) => s.Settings.Single(d => d.Id.Key == key);

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ParsesEveryOwnerOfTheRealDump()
    {
        (IReadOnlyList<string> owners, Dictionary<string, string> schemas) = LoadFixture();
        Assert.HasCount(11, owners);
        CollectionAssert.IsSubsetOf((string[])["Recorder", "Scanner"], owners.ToList());
        CollectionAssert.Contains(owners.ToList(), "source.RTL-TCP");
        var parsed = owners.ToDictionary(o => o, o => SchemaParser.Parse(schemas[o]));
        foreach (KeyValuePair<string, ParsedSchema> kv in parsed)
        {
            Assert.AreEqual(kv.Key, kv.Value.Owner);
            Assert.IsEmpty(kv.Value.Problems, kv.Key + ": " + string.Join("; ", kv.Value.Problems));
        }

        SettingDescriptor mode = Find(parsed["Radio"], "mode");
        Assert.AreEqual(SettingType.Enum, mode.Type);
        Assert.HasCount(8, mode.Options);
        Assert.AreEqual("WFM", mode.Options[0].Value);
        Assert.AreEqual("WFM", mode.Options[0].Label);
        Assert.AreEqual(Tier.Simple, mode.Tier);
        Assert.StartsWith("How the radio turns", mode.Help.Short, StringComparison.Ordinal);
        Assert.AreEqual(new SettingId("Radio", "mode"), mode.Id);

        SettingDescriptor gain = Find(parsed["source.RTL-SDR"], "gain");
        Assert.AreEqual(SettingType.Float, gain.Type);
        Assert.AreEqual(0, gain.Min);
        Assert.AreEqual(49.6, gain.Max);
        Assert.AreEqual(0.1, gain.Step);
        Assert.AreEqual("dB", gain.Unit);
        Assert.AreEqual("gainMode=='manual'", gain.VisibleWhen);
        Assert.IsFalse(gain.Visible);

        Assert.IsTrue(Find(parsed["Radio"], "signalDbfs").ReadOnly);
        Assert.IsFalse(parsed["Radio"].Values.ContainsKey("signalDbfs"), "readOnly values are null and not stored");
        Assert.AreEqual(JsonValueKind.String, parsed["Radio"].Values["mode"].ValueKind);
        SettingDescriptor path = Find(parsed["source.File"], "path");
        Assert.AreEqual(SettingType.File, path.Type);
        CollectionAssert.AreEqual(new List<string> { ".wav" }, path.FileExtensions.ToArray());
        Assert.AreEqual("", Find(parsed["source.RTL-SDR"], "device").Options.Single().Value, "no dongle: the engine's one placeholder choice");
        Assert.AreEqual(SettingType.Folder, Find(parsed["Recorder"], "folder").Type);

        SettingDescriptor host = Find(parsed["source.RTL-TCP"], "host");
        Assert.AreEqual(SettingType.String, host.Type);
        Assert.AreEqual(Tier.Simple, host.Tier);
        Assert.AreEqual("localhost", parsed["source.RTL-TCP"].Values["host"].GetString());
    }

    // R6: every row a user can change has the full help, so a help gap (RTL-TCP in 1d) is caught here, not in the help pack.
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FixtureHasFullHelpOnEveryRowSetting()
    {
        (IReadOnlyList<string> owners, Dictionary<string, string> schemas) = LoadFixture();
        var gaps = new List<string>();
        int checkedRows = 0;
        foreach (string owner in owners)
        {
            foreach (SettingDescriptor d in SchemaParser.Parse(schemas[owner]).Settings)
            {
                if (d.ReadOnly || d.Type == SettingType.Action)
                {
                    continue;
                }

                checkedRows++;
                if (string.IsNullOrWhiteSpace(d.Help.Detail) || string.IsNullOrWhiteSpace(d.Help.Effect) || string.IsNullOrWhiteSpace(d.Help.WhenToChange))
                {
                    gaps.Add(d.Id.ToString());
                }
            }
        }

        Assert.IsGreaterThan(40, checkedRows);
        Assert.IsEmpty(gaps, "missing detail, effect or whenToChange: " + string.Join(", ", gaps));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FixtureIsUtf8WithoutBom()
    {
        byte[] bytes = File.ReadAllBytes(FixturePath);
        Assert.AreEqual((byte)'{', bytes[0]);
        ParsedSchema radio = SchemaParser.Parse(LoadFixture().Schemas["Radio"]);
        Assert.IsTrue(Find(radio, "deemphasis").Options.Any(o => o.Label.Contains('µ', StringComparison.Ordinal)));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ToleratesHostileInput()
    {
        ParsedSchema matrix = SchemaParser.Parse("{\"owner\":\"x\",\"settings\":[{\"type\":\"matrix\",\"key\":\"m\"}]}");
        Assert.IsNotEmpty(matrix.Problems);
        Assert.HasCount(1, matrix.Settings);
        Assert.AreEqual(SettingType.Unknown, matrix.Settings[0].Type);
        Assert.AreEqual("matrix", matrix.Settings[0].RawType);

        ParsedSchema notArray = SchemaParser.Parse("{\"settings\":5}");
        Assert.IsNotEmpty(notArray.Problems);
        Assert.IsEmpty(notArray.Settings);

        ParsedSchema deep = SchemaParser.Parse(new string('[', 100_000));
        Assert.IsNotEmpty(deep.Problems);
        Assert.IsEmpty(deep.Settings);

        ParsedSchema huge = SchemaParser.Parse("{\"owner\":\"" + new string('a', 5 * 1024 * 1024) + "\"}");
        Assert.IsNotEmpty(huge.Problems);
        Assert.IsEmpty(huge.Settings);
        Assert.AreEqual("", huge.Owner);

        ParsedSchema nan = SchemaParser.Parse("{\"owner\":\"x\",\"settings\":[{\"key\":\"a\",\"min\":\"NaN\"}]}");
        Assert.IsNotEmpty(nan.Problems);
        Assert.HasCount(1, nan.Settings);
        Assert.AreEqual(0, nan.Settings[0].Min);

        ParsedSchema noKey = SchemaParser.Parse("{\"owner\":\"x\",\"settings\":[{\"label\":\"a\"},5,{\"key\":7},{\"key\":\"ok\"}]}");
        Assert.IsNotEmpty(noKey.Problems);
        CollectionAssert.AreEqual(new List<string> { "ok" }, noKey.Settings.Select(s => s.Id.Key).ToArray());

        ParsedSchema big = SchemaParser.Parse("{\"owner\":\"x\",\"settings\":[{\"key\":\"a\",\"max\":1e999}]}");
        Assert.AreEqual(0, big.Settings.Single().Max);
        Assert.IsNotEmpty(big.Problems);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void WellFormedNestingPast64IsRejected()
    {
        static string Nested(int arrays) =>
            "{\"owner\":\"x\",\"settings\":[{\"key\":\"a\",\"default\":" + new string('[', arrays) + new string(']', arrays) + "}]}";

        // Object (1) + settings array (2) + setting object (3) + N arrays: 61 is depth 64, 62 is depth 65.
        ParsedSchema ok = SchemaParser.Parse(Nested(61));
        Assert.IsEmpty(ok.Problems);
        Assert.HasCount(1, ok.Settings);

        ParsedSchema tooDeep = SchemaParser.Parse(Nested(62));
        Assert.IsNotEmpty(tooDeep.Problems);
        Assert.IsEmpty(tooDeep.Settings);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AppliesDocumentedDefaults()
    {
        ParsedSchema s = SchemaParser.Parse("{\"owner\":\"x\",\"settings\":[{\"key\":\"a\"}]}");
        Assert.IsEmpty(s.Problems);
        SettingDescriptor d = s.Settings.Single();
        Assert.AreEqual("", d.Label);
        Assert.AreEqual(0, d.Step);
        Assert.IsTrue(d.Visible);
        Assert.IsFalse(d.ReadOnly);
        Assert.AreEqual(Tier.Simple, d.Tier);
        Assert.AreEqual(SettingType.Unknown, d.Type);
        Assert.AreEqual("", d.RawType);
        Assert.AreEqual("", d.Help.Short);
    }
}
