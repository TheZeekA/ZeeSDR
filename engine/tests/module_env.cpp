// SPDX-License-Identifier: GPL-3.0-or-later
#include "module_env.h"

#include <vector>

namespace moduletest {

namespace {

struct Hooks {
    std::vector<std::function<void(const fs::path&)>> pre;
    std::vector<std::function<void()>> post;
};

Hooks& hooks() {
    static Hooks h;
    return h;
}

fs::path g_root;
zse_status g_initResult = ZSE_ERR_INTERNAL;

class ModuleEnv : public ::testing::Environment {
public:
    void SetUp() override {
        g_root = abitest::unicodeTempDir("modules");
        fs::create_directories(g_root / "config");
        for (auto& h : hooks().pre) h(g_root / "config");
        g_initResult = zse_init(abitest::u8(g_root / "config").c_str(), ZEESDR_TEST_MODULES_DIR);
        if (g_initResult != ZSE_OK) {
            ADD_FAILURE() << "zse_init: " << zse_last_error();
            return;
        }
        for (auto& h : hooks().post) h();
    }
    void TearDown() override {
        zse_set_event_callback(nullptr, nullptr);
        EXPECT_EQ(zse_shutdown(), ZSE_OK);
        std::error_code ec;
        fs::remove_all(g_root, ec);
    }
};

::testing::Environment* const g_env = ::testing::AddGlobalTestEnvironment(new ModuleEnv);

}  // namespace

bool onPreInit(std::function<void(const fs::path&)> hook) {
    hooks().pre.push_back(std::move(hook));
    return true;
}

bool onPostInit(std::function<void()> hook) {
    hooks().post.push_back(std::move(hook));
    return true;
}

const fs::path& root() { return g_root; }
zse_status initResult() { return g_initResult; }

std::string value(const char* owner, const char* key) {
    char buf[4096];
    size_t needed = 0;
    zse_status s = zse_get_value(owner, key, buf, sizeof buf, &needed);
    return s == ZSE_OK ? std::string(buf) : "<status " + std::to_string(s) + ">";
}

}  // namespace moduletest
