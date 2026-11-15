// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>
#include <zeesdr/events/signal.h>

using zeesdr::Signal;

TEST(Signal, SubscribeEmitUnsubscribe) {
    Signal<int> s;
    int sum = 0;
    auto id = s.subscribe([&](const int& v) { sum += v; });
    s.emit(2);
    s.emit(3);
    EXPECT_EQ(sum, 5);
    s.unsubscribe(id);
    s.emit(10);
    EXPECT_EQ(sum, 5);
}

TEST(Signal, UnsubscribeDuringEmitIsSafe) {
    Signal<int> s;
    int calls = 0;
    uint64_t id1 = 0, id2 = 0;
    id1 = s.subscribe([&](const int&) { ++calls; s.unsubscribe(id1); s.unsubscribe(id2); });
    id2 = s.subscribe([&](const int&) { ++calls; });
    s.emit(1);
    int first = calls;
    s.emit(1);
    EXPECT_EQ(first, 2);  // snapshot taken before handlers ran
    EXPECT_EQ(calls, first); // both gone after first emit
}
