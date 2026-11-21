// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>
#include <zeesdr/settings/lint.h>

using namespace zeesdr;

namespace {

SettingDescriptor good(const std::string& key) {
    SettingDescriptor d;
    d.key = key;
    d.label = key;
    d.type = SettingType::Float;
    d.min = 0;
    d.max = 10;
    d.defaultValue = 5.0;
    d.tier = Tier::Simple;
    d.help = {"short", "detail", "effect", "when to change"};
    return d;
}

bool hasError(const std::vector<LintError>& errs, const std::string& key, const std::string& needle) {
    for (const auto& e : errs)
        if (e.key == key && e.message.find(needle) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST(Lint, CleanSchemaHasNoErrors) {
    auto a = good("a");
    auto b = good("b");
    b.visibleWhen = "a && @tier == 'simple'";
    b.related = {"a"};
    auto c = good("c");
    c.type = SettingType::Enum;
    c.options = {{"x", "X", ""}, {"y", "Y", ""}};
    c.defaultValue = "y";
    auto act = good("go");
    act.type = SettingType::Action;
    act.defaultValue = nullptr;
    EXPECT_TRUE(lintOwner("m", {a, b, c, act}).empty());
}

TEST(Lint, MissingShortHelp) {
    auto d = good("a");
    d.help.shortText = "";
    auto errs = lintOwner("m", {d});
    ASSERT_EQ(errs.size(), 1u);
    EXPECT_EQ(errs[0].owner, "m");
    EXPECT_EQ(errs[0].key, "a");
    EXPECT_NE(errs[0].message.find("help.shortText"), std::string::npos);
}

TEST(Lint, SimpleNeedsFullHelp) {
    auto d = good("a");
    d.help.detail = "";
    d.help.effect = "";
    d.help.whenToChange = "";
    auto errs = lintOwner("m", {d});
    EXPECT_TRUE(hasError(errs, "a", "simple-tier setting is missing help.detail"));
    EXPECT_TRUE(hasError(errs, "a", "simple-tier setting is missing help.effect"));
    EXPECT_TRUE(hasError(errs, "a", "simple-tier setting is missing help.whenToChange"));

    d.tier = Tier::Advanced;  // advanced only needs shortText
    EXPECT_TRUE(lintOwner("m", {d}).empty());
}

TEST(Lint, BadExpression) {
    auto d = good("a");
    d.visibleWhen = "a &&";
    auto errs = lintOwner("m", {d});
    ASSERT_EQ(errs.size(), 1u);
    EXPECT_NE(errs[0].message.find("visibleWhen"), std::string::npos);
}

TEST(Lint, UnknownReference) {
    auto d = good("a");
    d.visibleWhen = "nosuch == 1";
    auto errs = lintOwner("m", {d});
    EXPECT_TRUE(hasError(errs, "a", "unknown setting 'nosuch'"));
}

TEST(Lint, UnknownContextVar) {
    auto d = good("a");
    d.visibleWhen = "@bogus == 1";
    auto errs = lintOwner("m", {d});
    EXPECT_TRUE(hasError(errs, "a", "unknown context variable '@bogus'"));

    d.visibleWhen = "@source == 'x' || @tier == 'simple'";
    EXPECT_TRUE(lintOwner("m", {d}).empty());
}

TEST(Lint, EnumDefaultNotInOptions) {
    auto d = good("a");
    d.type = SettingType::Enum;
    d.defaultValue = "z";
    EXPECT_TRUE(hasError(lintOwner("m", {d}), "a", "at least one option"));

    d.options = {{"x", "X", ""}};
    EXPECT_TRUE(hasError(lintOwner("m", {d}), "a", "enum default \"z\" is not one of the options"));

    d.defaultValue = "x";
    EXPECT_TRUE(lintOwner("m", {d}).empty());
}

TEST(Lint, EnumDuplicateOptionValue) {
    auto d = good("a");
    d.type = SettingType::Enum;
    d.options = {{"x", "X", ""}, {"x", "X2", ""}};
    d.defaultValue = "x";
    EXPECT_TRUE(hasError(lintOwner("m", {d}), "a", "duplicate enum option value 'x'"));
}

TEST(Lint, DefaultOutOfRange) {
    auto d = good("a");
    d.defaultValue = 11.0;
    EXPECT_TRUE(hasError(lintOwner("m", {d}), "a", "outside"));
    d.defaultValue = -1;
    EXPECT_TRUE(hasError(lintOwner("m", {d}), "a", "outside"));

    d.min = d.max = 0;  // unbounded: no range check
    d.defaultValue = 1000.0;
    EXPECT_TRUE(lintOwner("m", {d}).empty());
}

TEST(Lint, IntDefaultOutOfRange) {
    auto d = good("n");
    d.type = SettingType::Int;
    d.min = 1;
    d.max = 8;
    d.defaultValue = 9;
    EXPECT_TRUE(hasError(lintOwner("m", {d}), "n", "outside"));
    d.defaultValue = 0;
    EXPECT_TRUE(hasError(lintOwner("m", {d}), "n", "outside"));
    d.defaultValue = 8;
    EXPECT_TRUE(lintOwner("m", {d}).empty());
}

TEST(Lint, FrequencyDefaultOutOfRange) {
    auto d = good("f");
    d.type = SettingType::Frequency;
    d.min = 24e6;
    d.max = 1766e6;
    d.defaultValue = 10e6;
    EXPECT_TRUE(hasError(lintOwner("m", {d}), "f", "outside"));
    d.defaultValue = 2e9;
    EXPECT_TRUE(hasError(lintOwner("m", {d}), "f", "outside"));
    d.defaultValue = 100e6;
    EXPECT_TRUE(lintOwner("m", {d}).empty());
}

TEST(Lint, DuplicateKey) {
    auto errs = lintOwner("m", {good("a"), good("a")});
    ASSERT_EQ(errs.size(), 1u);
    EXPECT_NE(errs[0].message.find("duplicate key"), std::string::npos);
}

TEST(Lint, RelatedMustExist) {
    auto d = good("a");
    d.related = {"ghost"};
    EXPECT_TRUE(hasError(lintOwner("m", {d}), "a", "related setting 'ghost' does not exist"));
}

TEST(Lint, ActionNeedsNoDefault) {
    auto d = good("go");
    d.type = SettingType::Action;
    d.defaultValue = nullptr;
    d.min = 0;
    d.max = 10;
    EXPECT_TRUE(lintOwner("m", {d}).empty());
}

TEST(Lint, ReadOnlyNeedsOnlyShortHelp) {
    auto level = good("level");
    level.readOnly = true;
    level.help = {"Signal level of the received station", "", "", ""};  // simple tier, short help only
    EXPECT_TRUE(lintOwner("m", {level}).empty());

    level.help.shortText.clear();
    EXPECT_TRUE(hasError(lintOwner("m", {level}), "level", "missing help.shortText"));
}

TEST(Lint, ReadOnlyActionIsError) {
    auto act = good("go");
    act.type = SettingType::Action;
    act.defaultValue = nullptr;
    act.readOnly = true;
    EXPECT_TRUE(hasError(lintOwner("m", {act}), "go", "read-only"));
}

TEST(Lint, FileExtensionsRules) {
    auto file = good("path");
    file.type = SettingType::File;
    file.defaultValue = "";
    file.fileExtensions = {".wav", ".iq"};
    EXPECT_TRUE(lintOwner("m", {file}).empty());

    file.fileExtensions = {".wav", "raw"};
    EXPECT_TRUE(hasError(lintOwner("m", {file}), "path", "'raw'"));
    file.fileExtensions = {""};
    EXPECT_TRUE(hasError(lintOwner("m", {file}), "path", "must start with '.'"));

    auto num = good("n");
    num.fileExtensions = {".wav"};
    EXPECT_TRUE(hasError(lintOwner("m", {num}), "n", "fileExtensions"));
}

TEST(Lint, FolderRules) {
    auto folder = good("dir");
    folder.type = SettingType::Folder;
    folder.defaultValue = "C:\\Rec";
    EXPECT_TRUE(lintOwner("m", {folder}).empty());

    auto ro = folder;
    ro.readOnly = true;
    EXPECT_TRUE(hasError(lintOwner("m", {ro}), "dir", "folder setting cannot be read-only"));

    auto ext = folder;
    ext.fileExtensions = {".wav"};
    EXPECT_TRUE(hasError(lintOwner("m", {ext}), "dir", "fileExtensions"));

    // Review M5: the default is checked with folderPathProblem; "" (unset) is allowed
    auto unset = folder;
    unset.defaultValue = "";
    EXPECT_TRUE(lintOwner("m", {unset}).empty());
    auto relative = folder;
    relative.defaultValue = "recordings";
    EXPECT_TRUE(hasError(lintOwner("m", {relative}), "dir", "folder default is not a valid folder path"));
    auto unc = folder;
    unc.defaultValue = "\\\\nas\\share";
    EXPECT_TRUE(hasError(lintOwner("m", {unc}), "dir", "folder default is not a valid folder path"));
    auto number = folder;
    number.defaultValue = 5;
    EXPECT_TRUE(hasError(lintOwner("m", {number}), "dir", "must be a string"));
}

// Phase 3b: every network owner is off by default and has the "allowLan" bool (off), which the shell's LAN guard keys on.
TEST(Lint, NetworkOwnersHaveAllowLan) {
    auto boolSetting = [](const char* key, bool def) {
        auto d = good(key);
        d.type = SettingType::Bool;
        d.defaultValue = def;
        d.min = d.max = 0;
        return d;
    };
    const std::vector<SettingDescriptor> ok = {boolSetting("enabled", false), boolSetting("allowLan", false)};
    for (const char* owner : {"Rigctl Server", "Rigctl Client", "IQ Exporter", "sink.Radio.Network"})
        EXPECT_TRUE(lintOwner(owner, ok).empty()) << owner;
    EXPECT_TRUE(hasError(lintOwner("Rigctl Server", {boolSetting("enabled", false)}), "allowLan", "needs a bool"));
    EXPECT_TRUE(hasError(lintOwner("IQ Exporter", {boolSetting("enabled", true), boolSetting("allowLan", false)}), "enabled",
                         "defaults to false"));
    EXPECT_TRUE(hasError(lintOwner("sink.Radio.Network", {boolSetting("enabled", false), boolSetting("allowLan", true)}),
                         "allowLan", "defaults to false"));
    EXPECT_TRUE(lintOwner("Radio", {boolSetting("x", true)}).empty()) << "other owners are not network owners";
}
