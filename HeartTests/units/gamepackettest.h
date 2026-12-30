/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#ifndef GAMEPACKETTEST_H
#define GAMEPACKETTEST_H

#include "test.h"

#include <QtTest>

/**
 * @brief The GamePacketTest class pins the §3.4.1 framing (issue #272,
 *        M2): header layout / maxPayload == 1182, CRC round-trip and
 *        corruption drop, 300 KB split/reassemble byte-equality,
 *        GamePacketParser cmd resolution, and GameUdpSocket loopback
 *        (session open, per-channel delivery, Meta ack, fragmentation).
 */
class GamePacketTest : public Test {
public:
    void test() override;
};

#endif // GAMEPACKETTEST_H
