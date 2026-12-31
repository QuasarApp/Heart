/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#include "gamepackettest.h"

#include <abstractdata.h>
#include <gamepacket.h>
#include <gamepacketparser.h>
#include <gameudpsocket.h>
#include <hostaddress.h>

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QThread>

namespace {

class TestPackage : public QH::PKG::AbstractData {
    QH_PACKAGE("GamePacketTestPackage")
public:
    QString text;

protected:
    QDataStream &fromStream(QDataStream &stream) override {
        stream >> text;
        return stream;
    }
    QDataStream &toStream(QDataStream &stream) const override {
        stream << text;
        return stream;
    }
};

bool waitUntil(const std::function<bool()> &predicate, int timeoutMs = 3000) {
    QDeadlineTimer deadline(timeoutMs);
    while (!deadline.hasExpired()) {
        if (predicate()) {
            return true;
        }
        QCoreApplication::processEvents();
        QTest::qSleep(5);
    }
    return predicate();
}

QH::GamePacket makePacket(quint8 channel, quint32 session, quint32 seq, quint16 cmd,
                          const QByteArray &payload) {
    QH::GamePacket packet;
    packet.channel = channel;
    packet.session = session;
    packet.seq = seq;
    packet.cmd = cmd;
    packet.payload = payload;
    return packet;
}

void roundTripTest() {
    QCOMPARE(QH::GamePacket::Magic, quint16(0x4543));
    QCOMPARE(QH::GamePacket::headerSize(), 16u);
    QCOMPARE(QH::GamePacket::fixedSize(), 18u);
    QCOMPARE(QH::GamePacket::maxPayload(), 1182u);

    // GamePacket is a StreamBase: toBytes() returns the datagram.
    static_assert(std::is_base_of_v<QH::StreamBase, QH::GamePacket>);
    const auto packet = makePacket(1, 42, 7, 0x1234, QByteArray("hello"));
    QVERIFY(packet.isValid());
    const QByteArray datagram = packet.toBytes();
    QCOMPARE(datagram.size(), 18 + 5);
    QCOMPARE(static_cast<quint16>((static_cast<quint8>(datagram[0]) << 8)
                                  | static_cast<quint8>(datagram[1])), quint16(0x4543));
    QCOMPARE(datagram[2], static_cast<char>(1)); // version @ 2
    QCOMPARE(datagram[3], static_cast<char>(1)); // channel @ 3

    QH::GamePacket parsed;
    QVERIFY(parsed.fromBytes(datagram));
    QCOMPARE(parsed.session, quint32(42));
    QCOMPARE(parsed.seq, quint32(7));
    QCOMPARE(parsed.cmd, quint16(0x1234));
    QCOMPARE(parsed.payload, QByteArray("hello"));
    QVERIFY(!parsed.isFragment());
    QVERIFY(!parsed.isLastFragment());

    // The StreamBase stream-operator path (fromStream/toStream) too.
    QH::GamePacket viaStream;
    {
        QDataStream stream(datagram);
        stream >> viaStream;
    }
    QCOMPARE(viaStream.payload, QByteArray("hello"));
    QCOMPARE(viaStream.session, quint32(42));

    // Corrupt payload byte -> CRC drop; bad magic and truncation too.
    QByteArray corrupted = datagram;
    corrupted[16] ^= 0xFF;
    QVERIFY(!parsed.fromBytes(corrupted));
    corrupted = datagram;
    corrupted[0] = '\0';
    QVERIFY(!parsed.fromBytes(corrupted));
    QVERIFY(!parsed.fromBytes(datagram.left(10)));
    // A failed parse leaves the previous value untouched.
    QCOMPARE(parsed.payload, QByteArray("hello"));
}

void fragmentationTest() {
    QByteArray big(300 * 1024, '\0');
    for (int i = 0; i < big.size(); ++i) {
        big[i] = static_cast<char>(i % 251);
    }
    const auto whole = makePacket(0, 9, 3, 0xABCD, big);
    const QVector<QH::GamePacket> fragments = QH::GamePacket::split(whole);
    QVERIFY(fragments.size() > 200);
    for (const QH::GamePacket &fragment : fragments) {
        QVERIFY(fragment.isFragment());
        QVERIFY(fragment.payload.size() <= static_cast<int>(QH::GamePacket::maxPayload()));
        const QByteArray datagram = fragment.toBytes();
        QVERIFY(!datagram.isEmpty());
        QVERIFY(datagram.size() <= 1200);
        QH::GamePacket reparsed;
        QVERIFY(reparsed.fromBytes(datagram));
        QCOMPARE(reparsed.fragmentIndex(), fragment.fragmentIndex());
        QCOMPARE(reparsed.isLastFragment(), fragment.isLastFragment());
    }
    // Reassemble from a shuffled order.
    QVector<QH::GamePacket> shuffled = fragments;
    std::reverse(shuffled.begin(), shuffled.end());
    QH::GamePacket reassembled;
    QVERIFY(QH::GamePacket::reassemble(shuffled, reassembled));
    QCOMPARE(reassembled.payload, big);
    QCOMPARE(reassembled.session, quint32(9));
    QCOMPARE(reassembled.cmd, quint16(0xABCD));
    QVERIFY(!reassembled.isFragment());

    // A missing fragment and a duplicate must not reassemble.
    QVector<QH::GamePacket> missing = fragments;
    missing.removeAt(5);
    QVERIFY(!QH::GamePacket::reassemble(missing, reassembled));
    QVector<QH::GamePacket> duplicate = fragments;
    duplicate[1] = duplicate[0];
    QVERIFY(!QH::GamePacket::reassemble(duplicate, reassembled));
}

void parserTest() {
    // GamePacketParser is an iParser (registry inherited, not duplicated)
    // and GameUdpSocket is an Async - the Heart base classes.
    static_assert(std::is_base_of_v<QH::iParser, QH::GamePacketParser>);
    static_assert(std::is_base_of_v<QH::Async, QH::GameUdpSocket>);

    QH::GamePacketParser parser;
    QCOMPARE(parser.parserId(), QStringLiteral("GamePacketParser"));
    QCOMPARE(parser.version(), QH::GamePacket::Version);
    parser.registerPackageType<TestPackage>();
    QVERIFY(parser.checkCommand(TestPackage::command()));
    QVERIFY(!parser.registeredTypes().isEmpty());
    QVERIFY(parser.multiVersionPackages().isEmpty());
    QVERIFY(parser.genPackage(TestPackage::command()) != nullptr);
    QVERIFY(parser.genPackage(quint16(0x00FF)) == nullptr);

    TestPackage original;
    original.text = QStringLiteral("round-trip");
    QH::Package package;
    QVERIFY(original.toPackage(package, QH::DistVersion{}));
    const auto packet = makePacket(2, 1, 0, package.hdr.command, package.data);
    QSharedPointer<QH::PKG::AbstractData> parsed;
    QVERIFY(parser.parse(packet, parsed));
    QVERIFY(parsed != nullptr);
    QCOMPARE(parsed->toBytes(), original.toBytes());

    const auto unknown = makePacket(2, 1, 1, quint16(0x00FF), QByteArray());
    parsed = QSharedPointer<QH::PKG::AbstractData>(new TestPackage());
    QVERIFY(!parser.parse(unknown, parsed));
    QVERIFY(parsed.isNull());
    QCOMPARE(parser.unknownCommandCount(), quint64(1));

    // iParser::parsePackage() itself: valid data is Processed and
    // dispatched via dataReceived(); a mismatched header is an Error.
    TestPackage direct;
    direct.text = QStringLiteral("direct");
    QH::Package directPackage;
    QVERIFY(direct.toPackage(directPackage, QH::DistVersion{}));
    QSharedPointer<QH::PKG::AbstractData> received;
    QObject::connect(&parser, &QH::GamePacketParser::dataReceived,
                     [&](const QSharedPointer<QH::PKG::AbstractData> &data, const QH::Header &) {
                         received = data;
                     });
    QCOMPARE(parser.parsePackage(QSharedPointer<TestPackage>::create(direct),
                                 directPackage.hdr, nullptr),
             QH::ParserResult::Processed);
    QVERIFY(received != nullptr);
    QCOMPARE(static_cast<TestPackage *>(received.data())->text, QStringLiteral("direct"));

    QH::Header wrongHeader = directPackage.hdr;
    wrongHeader.command = TestPackage::command() + 1;
    QCOMPARE(parser.parsePackage(QSharedPointer<TestPackage>::create(direct),
                                 wrongHeader, nullptr),
             QH::ParserResult::Error);
    QCOMPARE(parser.parsePackage(nullptr, directPackage.hdr, nullptr), QH::ParserResult::Error);
}

void socketTest() {
    constexpr int serverPort = TEST_PORT + 20;
    constexpr int clientPort = TEST_PORT + 21;
    QH::GameUdpSocket server;
    QH::GameUdpSocket client;
    QVERIFY(server.bind(QH::HostAddress(TEST_LOCAL_HOST, serverPort)));
    QVERIFY(client.connectTo(QH::HostAddress(TEST_LOCAL_HOST, serverPort)));

    int serverOpenedSession = -1;
    QByteArray serverGot;
    QH::GameChannel serverGotChannel = QH::GameChannel::Snapshot;
    QObject::connect(&server, &QH::GameUdpSocket::packetReceived,
                     [&](int sessionId, QH::GameChannel ch, const QH::GamePacket &pkt) {
                         serverGotChannel = ch;
                         serverGot = pkt.payload;
                         serverOpenedSession = sessionId;
                     });

    client.sendTo(1, QH::GameChannel::Input, quint16(77), QByteArray("hello"));
    QVERIFY(waitUntil([&] { return serverOpenedSession == 1; }));
    QCOMPARE(serverGot, QByteArray("hello"));
    QCOMPARE(serverGotChannel, QH::GameChannel::Input);

    QByteArray clientGot;
    QObject::connect(&client, &QH::GameUdpSocket::packetReceived,
                     [&](int, QH::GameChannel, const QH::GamePacket &pkt) {
                         clientGot = pkt.payload;
                     });

    // Meta is reliable: the ack must drain the send cache.
    server.sendTo(1, QH::GameChannel::Meta, quint16(88), QByteArray("meta"));
    QVERIFY(waitUntil([&] { return clientGot == QByteArray("meta"); }));
    QVERIFY(waitUntil([&] { return server.pendingReliableCount() == 0; }));
    QVERIFY(server.ackCount() >= 1);

    // A 5 KB snapshot is fragmented on the wire and reassembled whole.
    QByteArray big(5000, 'x');
    server.sendTo(1, QH::GameChannel::Snapshot, quint16(99), big);
    QVERIFY(waitUntil([&] { return clientGot.size() == big.size(); }));
    QCOMPARE(clientGot, big);

    // Broadcast reaches the client with session 0.
    clientGot.clear();
    server.sendBroadcast(QH::GameChannel::Chat, quint16(55), QByteArray("all"));
    QVERIFY(waitUntil([&] { return clientGot == QByteArray("all"); }));

    // sendData() carries an AbstractData through toPackage(): the server
    // parses it back with GamePacketParser on the received cmd/payload.
    QH::GamePacketParser parser;
    parser.registerPackageType<TestPackage>();
    QString serverText;
    QObject::connect(&server, &QH::GameUdpSocket::packetReceived,
                     [&](int, QH::GameChannel, const QH::GamePacket &pkt) {
                         QSharedPointer<QH::PKG::AbstractData> data;
                         if (parser.parse(pkt, data)) {
                             serverText = static_cast<TestPackage *>(data.data())->text;
                         }
                     });
    TestPackage sent;
    sent.text = QStringLiteral("via-sendData");
    QVERIFY(client.sendData(&sent, 1, QH::GameChannel::Chat) != 0u);
    QVERIFY(waitUntil([&] { return serverText == QStringLiteral("via-sendData"); }));

    server.close(1);
    client.close();
    server.close();
}

} // namespace

void threadTest() {
    // The Async dispatch: sockets live on their own IO threads, the
    // calls below come from the main thread and must be forwarded.
    QThread serverThread;
    QThread clientThread;
    serverThread.start();
    clientThread.start();

    {
        QH::GameUdpSocket server(&serverThread);
        QH::GameUdpSocket client(&clientThread);
        QVERIFY(server.bind(QH::HostAddress(TEST_LOCAL_HOST, TEST_PORT + 22)));
        QVERIFY(client.connectTo(QH::HostAddress(TEST_LOCAL_HOST, TEST_PORT + 22)));

        QByteArray serverGot;
        QObject::connect(&server, &QH::GameUdpSocket::packetReceived,
                         [&](int, QH::GameChannel, const QH::GamePacket &pkt) {
                             serverGot = pkt.payload;
                         });
        client.sendTo(1, QH::GameChannel::Input, quint16(77), QByteArray("threaded"));
        QVERIFY(waitUntil([&] { return serverGot == QByteArray("threaded"); }));

        server.close();
        client.close();
        // Sockets are destroyed (closing on their IO threads) before
        // the threads stop, as with any Async-based Heart object.
    }
    serverThread.quit();
    clientThread.quit();
    QVERIFY(serverThread.wait(3000));
    QVERIFY(clientThread.wait(3000));
}

void GamePacketTest::test() {
    roundTripTest();
    fragmentationTest();
    parserTest();
    socketTest();
    threadTest();
}

