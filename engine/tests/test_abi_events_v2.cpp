// SPDX-License-Identifier: GPL-3.0-or-later
// ABI v2 groundwork: version query and pinned event numbers. The engine Environment lives in test_engine_abi.cpp.
#include "abi_test_util.h"

using namespace abitest;

static_assert(ZSE_EVT_SETTING_CHANGED == 1 && ZSE_EVT_SCHEMA_CHANGED == 2 && ZSE_EVT_SOURCE_STARTED == 3 &&
              ZSE_EVT_SOURCE_STOPPED == 4 && ZSE_EVT_DEVICE_LOST == 5 && ZSE_EVT_OVERLOAD == 6 &&
              ZSE_EVT_SAMPLE_RATE_CHANGED == 7 && ZSE_EVT_VFO_CHANGED == 8 && ZSE_EVT_FFT_RING_CHANGED == 9 &&
              ZSE_EVT_LOG == 10 && ZSE_EVT_EVENTS_DROPPED == 11);
static_assert(ZSE_EVT_TELEMETRY == 12 && ZSE_EVT_VISIBILITY_CHANGED == 13 && ZSE_EVT_FREQUENCY_CHANGED == 14 &&
              ZSE_EVT_VIEW_CHANGED == 15 && ZSE_EVT_MODULES_CHANGED == 16);

TEST(AbiV2, VersionIs2) {
    REQUIRE_ENGINE();
    // A failing call leaves a last error; zse_abi_version must not touch it.
    EXPECT_EQ(zse_select_source("no such source"), ZSE_ERR_NOT_FOUND);
    const std::string before = zse_last_error();
    ASSERT_FALSE(before.empty());
    EXPECT_EQ(zse_abi_version(), 2u);
    EXPECT_EQ(ZSE_ABI_VERSION, 2u);
    EXPECT_EQ(std::string(zse_last_error()), before);
}

TEST(AbiV2, EventNumbersArePinned) {
    const std::pair<int, int> pinned[] = {
        {ZSE_EVT_SETTING_CHANGED, 1}, {ZSE_EVT_SCHEMA_CHANGED, 2}, {ZSE_EVT_SOURCE_STARTED, 3},
        {ZSE_EVT_SOURCE_STOPPED, 4},  {ZSE_EVT_DEVICE_LOST, 5},    {ZSE_EVT_OVERLOAD, 6},
        {ZSE_EVT_SAMPLE_RATE_CHANGED, 7}, {ZSE_EVT_VFO_CHANGED, 8}, {ZSE_EVT_FFT_RING_CHANGED, 9},
        {ZSE_EVT_LOG, 10},            {ZSE_EVT_EVENTS_DROPPED, 11}, {ZSE_EVT_TELEMETRY, 12},
        {ZSE_EVT_VISIBILITY_CHANGED, 13}, {ZSE_EVT_FREQUENCY_CHANGED, 14}, {ZSE_EVT_VIEW_CHANGED, 15},
        {ZSE_EVT_MODULES_CHANGED, 16}};
    for (auto& [actual, expected] : pinned) EXPECT_EQ(actual, expected);
}
