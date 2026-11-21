// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr_net: sends what a ByteRing holds to one TCP connection until the connection ends (Phase 3c; the network sink
// and the IQ exporter). Runs on the connection's own thread.
//  - A send that makes no progress for 3 s (Connection::sendAll's budget) ends it as Stalled.
//  - Bytes the program sends are read and thrown away, at most 4 KiB per read and at most 16 reads per 5 ms slice, so
//    a program that floods ZeeSDR cannot make the thread spin (security review M5).
//  - After the program half-closes (it sends FIN), sending goes on until a send fails (M4).
//  - When the ring is empty the thread waits in slices of 5 ms.
//  - The caller cancels the connection afterwards, so every end the server causes closes abortively (ruling I1).
#pragma once
#include <atomic>
#include "byte_ring.h"
#include "listener.h"

namespace zeesdr::net {

enum class PumpEnd { Stalled, Closed, Stopped };

PumpEnd pumpRing(ByteRing& ring, Connection& conn, const std::atomic<bool>* stop = nullptr);

}  // namespace zeesdr::net
