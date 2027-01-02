/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#ifndef STREAMPACKETTEST_H
#define STREAMPACKETTEST_H

#include "test.h"

#include <QtTest>

/**
 * @brief The StreamPacketTest class pins the §3.4.1 framing (issue #272,
 *        M2): header layout / maxPayload == 1182, CRC round-trip and
 *        corruption drop, 300 KB split/reassemble byte-equality (plus the
 *        split() fragment-count bound), StreamPacketParser cmd resolution,
 *        StreamUdpSocket loopback (session open, per-channel delivery,
 *        Meta ack, fragmentation, wire-session validation, send-result
 *        propagation), relay-mode framing (version 2 + relay session on
 *        sends, broadcasts and acks), and AbstractNode client/server round
 *        trips.
 */
class StreamPacketTest : public Test {
public:
    void test() override;
};

#endif // STREAMPACKETTEST_H
