/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#include "streampackettest.h"

#include <abstractdata.h>
#include <abstractnode.h>
#include <datasender.h>
#include <streampacket.h>
#include <streampacketparser.h>
#include <streamudpsocket.h>
#include <streamclient.h>
#include <streamserver.h>
#include <hostaddress.h>
#include <multiversiondata.h>

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QThread>

namespace {

class TestPackage : public QH::PKG::AbstractData {
    QH_PACKAGE("StreamPacketTestPackage")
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

// Serializers start at version 1 (no version 0): forcing DistVersion{}
// (0:0) on send would pick no serializer and drop the payload, so the
// UDP path must send this at its latest supported version instead.
class MultiVersionTestPackage : public QH::PKG::MultiversionData {
    QH_PACKAGE("StreamPacketTestMultiVersionPackage")
public:
    int v1 = 0;
    int v2 = 0;
    int lastSerializedTo = 0;

    MultiVersionTestPackage() : QH::PKG::MultiversionData({
        {1, {
            // from
            [this](QDataStream &stream) -> QDataStream & {
                stream >> v1;
                return stream;
            },
            // to
            [this](QDataStream &stream) -> QDataStream & {
                lastSerializedTo = 1;
                stream << v1;
                return stream;
            },
        }},
        {2, {
            // from
            [this](QDataStream &stream) -> QDataStream & {
                stream >> v1;
                stream >> v2;
                return stream;
            },
            // to
            [this](QDataStream &stream) -> QDataStream & {
                lastSerializedTo = 2;
                stream << v1;
                stream << v2;
                return stream;
            },
        }},
    }) {}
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

QH::StreamPacket makePacket(quint8 channel, quint32 session, quint32 seq, quint16 cmd,
                          const QByteArray &payload) {
    QH::StreamPacket packet;
    packet.channel = channel;
    packet.session = session;
    packet.seq = seq;
    packet.payloadCommand = cmd;
    packet.payload = payload;
    return packet;
}

void roundTripTest() {
    QCOMPARE(QH::StreamPacket::Magic, quint16(0x4543));
    QCOMPARE(QH::StreamPacket::headerSize(), 16u);
    QCOMPARE(QH::StreamPacket::fixedSize(), 18u);
    QCOMPARE(QH::StreamPacket::maxPayload(), 1182u);

    // StreamPacket is an AbstractData (and therefore a StreamBase):
    // toBytes() returns the datagram and QH_PACKAGE supplies cmd().
    static_assert(std::is_base_of_v<QH::PKG::AbstractData, QH::StreamPacket>);
    static_assert(std::is_base_of_v<QH::StreamBase, QH::StreamPacket>);
    const auto packet = makePacket(1, 42, 7, 0x1234, QByteArray("hello"));
    QVERIFY(packet.isValid());
    QCOMPARE(packet.cmd(), QH::StreamPacket::command());
    QCOMPARE(packet.cmdString(), QStringLiteral("StreamPacket"));
    const QByteArray datagram = packet.toBytes();
    QCOMPARE(datagram.size(), 18 + 5);
    QCOMPARE(static_cast<quint16>((static_cast<quint8>(datagram[0]) << 8)
                                  | static_cast<quint8>(datagram[1])), quint16(0x4543));
    QCOMPARE(datagram[2], static_cast<char>(1)); // version @ 2
    QCOMPARE(datagram[3], static_cast<char>(1)); // channel @ 3

    QH::StreamPacket parsed;
    QVERIFY(parsed.fromBytes(datagram));
    QCOMPARE(parsed.session, quint32(42));
    QCOMPARE(parsed.seq, quint32(7));
    QCOMPARE(parsed.payloadCommand, quint16(0x1234));
    QCOMPARE(parsed.payload, QByteArray("hello"));
    QVERIFY(!parsed.isFragment());
    QVERIFY(!parsed.isLastFragment());

    // The StreamBase stream-operator path (fromStream/toStream) too.
    QH::StreamPacket viaStream;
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
    // Frag tail 1 encodes no index ((0 << 1) | 1) and is invalid; the
    // CRC does not cover the frag tail, so the parse must reject it.
    corrupted = datagram;
    corrupted[corrupted.size() - 2] = '\0';
    corrupted[corrupted.size() - 1] = '\x01';
    QVERIFY(!parsed.fromBytes(corrupted));
    // A failed parse leaves the previous value untouched.
    QCOMPARE(parsed.payload, QByteArray("hello"));
}

void fragmentationTest() {
    QByteArray big(300 * 1024, '\0');
    for (int i = 0; i < big.size(); ++i) {
        big[i] = static_cast<char>(i % 251);
    }
    const auto whole = makePacket(0, 9, 3, 0xABCD, big);
    const QVector<QH::StreamPacket> fragments = QH::StreamPacket::split(whole);
    QVERIFY(fragments.size() > 200);
    for (const QH::StreamPacket &fragment : fragments) {
        QVERIFY(fragment.isFragment());
        QVERIFY(fragment.payload.size() <= static_cast<int>(QH::StreamPacket::maxPayload()));
        const QByteArray datagram = fragment.toBytes();
        QVERIFY(!datagram.isEmpty());
        QVERIFY(datagram.size() <= 1200);
        QH::StreamPacket reparsed;
        QVERIFY(reparsed.fromBytes(datagram));
        QCOMPARE(reparsed.fragmentIndex(), fragment.fragmentIndex());
        QCOMPARE(reparsed.isLastFragment(), fragment.isLastFragment());
    }
    // Reassemble from a shuffled order.
    QVector<QH::StreamPacket> shuffled = fragments;
    std::reverse(shuffled.begin(), shuffled.end());
    QH::StreamPacket reassembled;
    QVERIFY(QH::StreamPacket::reassemble(shuffled, reassembled));
    QCOMPARE(reassembled.payload, big);
    QCOMPARE(reassembled.session, quint32(9));
    QCOMPARE(reassembled.payloadCommand, quint16(0xABCD));
    QVERIFY(!reassembled.isFragment());

    // A missing fragment and a duplicate must not reassemble.
    QVector<QH::StreamPacket> missing = fragments;
    missing.removeAt(5);
    QVERIFY(!QH::StreamPacket::reassemble(missing, reassembled));
    QVector<QH::StreamPacket> duplicate = fragments;
    duplicate[1] = duplicate[0];
    QVERIFY(!QH::StreamPacket::reassemble(duplicate, reassembled));

    // split() rejects a payload that needs more fragments than the 16-bit
    // frag field can number, instead of wrapping the fragment index.
    const QByteArray overLimit(static_cast<int>(QH::StreamPacket::maxSplitPayload()) + 1, 'y');
    const auto tooBig = makePacket(0, 1, 1, 0x1111, overLimit);
    QVERIFY(QH::StreamPacket::split(tooBig).isEmpty());
    // The boundary itself is still splittable: exactly maxFragmentCount()
    // fragments with the largest encodable index on the last one.
    const QByteArray atLimit(static_cast<int>(QH::StreamPacket::maxSplitPayload()), 'z');
    const auto boundary = makePacket(0, 1, 1, 0x1111, atLimit);
    const QVector<QH::StreamPacket> boundaryFrags = QH::StreamPacket::split(boundary);
    QCOMPARE(boundaryFrags.size(), static_cast<int>(QH::StreamPacket::maxFragmentCount()));
    QVERIFY(boundaryFrags.last().isLastFragment());
    QCOMPARE(boundaryFrags.last().fragmentIndex(), QH::StreamPacket::maxFragmentIndex());
}

void parserTest() {
    static_assert(std::is_base_of_v<QH::iParser, QH::StreamPacketParser>);
    static_assert(std::is_base_of_v<QH::DataSender, QH::StreamUdpSocket>);
    static_assert(std::is_base_of_v<QH::AbstractNode, QH::StreamClient>);
    static_assert(std::is_base_of_v<QH::AbstractNode, QH::StreamServer>);

    auto *node = new QH::StreamServer();
    QH::StreamPacketParser &parser = *node->streamParser();
    QCOMPARE(parser.parserId(), QStringLiteral("StreamPacketParser"));
    QCOMPARE(parser.version(), QH::StreamPacket::Version);
    parser.registerPackageType<TestPackage>();
    QVERIFY(parser.checkCommand(TestPackage::command()));
    QVERIFY(!parser.registeredTypes().isEmpty());
    QVERIFY(parser.multiVersionPackages().isEmpty());
    QVERIFY(parser.genPackage(TestPackage::command()) != nullptr);
    QVERIFY(parser.genPackage(quint16(0x00FF)) == nullptr);

    // MultiversionData: registration records its DistVersion (iParser
    // inherited), and a latest-version (v2) payload parses back through
    // MultiversionData::fromStream()'s magic detection.
    parser.registerPackageType<MultiVersionTestPackage>();
    QVERIFY(parser.multiVersionPackages().contains(MultiVersionTestPackage::command()));
    MultiVersionTestPackage multiOriginal;
    multiOriginal.v1 = 10;
    multiOriginal.v2 = 20;
    QH::Package multiPackage;
    QVERIFY(multiOriginal.toPackage(multiPackage, multiOriginal.packageVersion()));
    QCOMPARE(multiOriginal.lastSerializedTo, 2);
    QSharedPointer<QH::PKG::AbstractData> multiParsed;
    QVERIFY(parser.parse(makePacket(2, 1, 2, multiPackage.hdr.command, multiPackage.data),
                         multiParsed));
    auto multiData = multiParsed.staticCast<MultiVersionTestPackage>();
    QVERIFY(multiData != nullptr);
    QCOMPARE(multiData->v1, 10);
    QCOMPARE(multiData->v2, 20);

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
    QObject::connect(&parser, &QH::StreamPacketParser::dataReceived,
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
    node->softDelete();
}

void socketTest() {
    constexpr int serverPort = TEST_PORT + 20;
    constexpr int clientPort = TEST_PORT + 21;
    auto *serverNode = new QH::StreamServer();
    auto *clientNode = new QH::StreamClient();
    QH::StreamUdpSocket &server = *serverNode->udpSocket();
    QH::StreamUdpSocket &client = *clientNode->udpSocket();
    QVERIFY(serverNode->run(TEST_LOCAL_HOST, serverPort));
    QVERIFY(clientNode->addNode(QH::HostAddress(TEST_LOCAL_HOST, serverPort)));
    serverNode->streamParser()->registerPackageType<TestPackage>();
    clientNode->streamParser()->registerPackageType<TestPackage>();

    int serverOpenedSession = -1;
    QByteArray serverGot;
    QH::StreamChannel serverGotChannel = QH::StreamChannel::Snapshot;
    QObject::connect(&server, &QH::StreamUdpSocket::packetReceived,
                     [&](int sessionId, QH::StreamChannel ch, const QH::StreamPacket &pkt) {
                         serverGotChannel = ch;
                         serverGot = pkt.payload;
                         serverOpenedSession = sessionId;
                     });

    client.sendTo(1, QH::StreamChannel::Input, quint16(77), QByteArray("hello"));
    QVERIFY(waitUntil([&] { return serverOpenedSession == 1; }));
    QCOMPARE(serverGot, QByteArray("hello"));
    QCOMPARE(serverGotChannel, QH::StreamChannel::Input);

    // A known endpoint sending wire session 0 afterwards is still the
    // session opened for it (1), not session 0.
    client.sendTo(0, QH::StreamChannel::Input, quint16(77), QByteArray("zero-again"));
    QVERIFY(waitUntil([&] { return serverOpenedSession == 1
                                   && serverGot == QByteArray("zero-again"); }));

    // A known endpoint may NOT use an unrelated non-zero wire session:
    // only wire session 0 or its own effective session (1) is accepted,
    // every other non-zero session is dropped even when no endpoint
    // owns it.
    const quint64 droppedBefore = server.droppedCount();
    client.sendTo(77, QH::StreamChannel::Input, quint16(77), QByteArray("wrong-session"));
    QVERIFY(waitUntil([&] { return server.droppedCount() > droppedBefore; }));
    QVERIFY(serverGot != QByteArray("wrong-session"));

    // ACKs must pass through the same wire-session gate. Previously the
    // onReadyRead() fast path handled them before dispatchReceived(), so a
    // known endpoint could use an unrelated session and increment ackCount().
    const quint64 droppedBeforeAck = server.droppedCount();
    const quint64 acksBefore = server.ackCount();
    client.sendTo(77, QH::StreamChannel::Meta, QH::StreamPacket::AckCmd,
                  QByteArray(4, '\0'));
    QVERIFY(waitUntil([&] { return server.droppedCount() > droppedBeforeAck; }));
    QCOMPARE(server.ackCount(), acksBefore);

    QByteArray clientGot;
    QObject::connect(&client, &QH::StreamUdpSocket::packetReceived,
                     [&](int, QH::StreamChannel, const QH::StreamPacket &pkt) {
                         clientGot = pkt.payload;
                     });

    // Meta is reliable: the ack must drain the send cache.
    server.sendTo(1, QH::StreamChannel::Meta, quint16(88), QByteArray("meta"));
    QVERIFY(waitUntil([&] { return clientGot == QByteArray("meta"); }));
    QVERIFY(waitUntil([&] { return server.pendingReliableCount() == 0; }));
    QVERIFY(server.ackCount() >= 1);

    // A 5 KB snapshot is fragmented on the wire and reassembled whole.
    QByteArray big(5000, 'x');
    server.sendTo(1, QH::StreamChannel::Snapshot, quint16(99), big);
    QVERIFY(waitUntil([&] { return clientGot.size() == big.size(); }));
    QCOMPARE(clientGot, big);

    // Broadcast reaches the client with session 0.
    clientGot.clear();
    server.sendBroadcast(QH::StreamChannel::Chat, quint16(55), QByteArray("all"));
    QVERIFY(waitUntil([&] { return clientGot == QByteArray("all"); }));

    // sendData() carries an AbstractData through toPackage(): the server
    // parses it back with StreamPacketParser on the received cmd/payload.
    QH::StreamPacketParser &parser = *serverNode->streamParser();
    parser.registerPackageType<TestPackage>();
    QString serverText;
    QObject::connect(&server, &QH::StreamUdpSocket::packetReceived,
                     [&](int, QH::StreamChannel, const QH::StreamPacket &pkt) {
                         QSharedPointer<QH::PKG::AbstractData> data;
                         if (pkt.payloadCommand == TestPackage::command() && parser.parse(pkt, data)) {
                             serverText = static_cast<TestPackage *>(data.data())->text;
                         }
                     });
    TestPackage sent;
    sent.text = QStringLiteral("via-sendData");
    QVERIFY(client.sendData(&sent, 1, QH::StreamChannel::Chat) != 0u);
    QVERIFY(waitUntil([&] { return serverText == QStringLiteral("via-sendData"); }));

    // MultiversionData over the socket: sent at its latest version
    // (packageVersion(), not DistVersion{}) and parsed back by the
    // server-side StreamPacketParser.
    parser.registerPackageType<MultiVersionTestPackage>();
    int multiV1 = -1;
    int multiV2 = -1;
    QObject::connect(&server, &QH::StreamUdpSocket::packetReceived,
                     [&](int, QH::StreamChannel, const QH::StreamPacket &pkt) {
                         QSharedPointer<QH::PKG::AbstractData> data;
                         if (pkt.payloadCommand == MultiVersionTestPackage::command()
                                 && parser.parse(pkt, data)) {
                             auto multi = static_cast<MultiVersionTestPackage *>(data.data());
                             multiV1 = multi->v1;
                             multiV2 = multi->v2;
                         }
                     });
    MultiVersionTestPackage multiSent;
    multiSent.v1 = 7;
    multiSent.v2 = 8;
    QVERIFY(client.sendData(&multiSent, 1, QH::StreamChannel::Chat) != 0u);
    QCOMPARE(multiSent.lastSerializedTo, 2);
    QVERIFY(waitUntil([&] { return multiV1 == 7 && multiV2 == 8; }));

    // A second client opening with wire session 0 gets a server-allocated
    // session, and packetReceived() reports that allocated id (not 0).
    auto *client2Node = new QH::StreamClient();
    QH::StreamUdpSocket &client2 = *client2Node->udpSocket();
    QVERIFY(client2Node->addNode(QH::HostAddress(TEST_LOCAL_HOST, serverPort)));
    int openedSession = -1;
    int receivedSession = -1;
    bool closedSession = false;
    QObject::connect(&server, &QH::StreamUdpSocket::sessionOpened,
                     [&](int sessionId, const QH::HostAddress &) { openedSession = sessionId; });
    QObject::connect(&server, &QH::StreamUdpSocket::packetReceived,
                     [&](int sessionId, QH::StreamChannel, const QH::StreamPacket &pkt) {
                         if (pkt.payload == QByteArray("second")) {
                             receivedSession = sessionId;
                         }
                     });
    QObject::connect(&server, &QH::StreamUdpSocket::sessionClosed,
                     [&](int sessionId, QH::StreamCloseReason reason) {
                         if (reason == QH::StreamCloseReason::Local) {
                             closedSession = true;
                         }
                     });
    client2.sendTo(0, QH::StreamChannel::Input, quint16(78), QByteArray("second"));
    QVERIFY(waitUntil([&] { return receivedSession != -1; }));
    QVERIFY(openedSession > 1); // 1 is taken by the first client
    QCOMPARE(receivedSession, openedSession);
    server.close(openedSession);
    QVERIFY(waitUntil([&] { return closedSession; }));
    client2.close();

    // The same exchange through the AbstractNode API: both endpoints are
    // real nodes with registered parsers, not standalone socket helpers.
    QString nodeServerText;
    QObject::connect(serverNode, &QH::StreamNode::dataReceived,
                     [&](const QSharedPointer<QH::PKG::AbstractData> &data,
                         const QH::Header &, int) {
        if (data->cmd() == TestPackage::command()) {
            nodeServerText = static_cast<TestPackage *>(data.data())->text;
        }
    });
    TestPackage nodeSent;
    nodeSent.text = QStringLiteral("node-client-to-server");
    QVERIFY(clientNode->sendData(&nodeSent, QH::HostAddress(TEST_LOCAL_HOST, serverPort)) != 0u);
    QVERIFY(waitUntil([&] { return nodeServerText == nodeSent.text; }));

    QString nodeClientText;
    QObject::connect(clientNode, &QH::StreamNode::dataReceived,
                     [&](const QSharedPointer<QH::PKG::AbstractData> &data,
                         const QH::Header &, int) {
        if (data->cmd() == TestPackage::command()) {
            nodeClientText = static_cast<TestPackage *>(data.data())->text;
        }
    });
    TestPackage nodeResponse;
    nodeResponse.text = QStringLiteral("node-server-to-client");
    QVERIFY(serverNode->sendData(&nodeResponse, 1, QH::StreamChannel::Meta) != 0u);
    QVERIFY(waitUntil([&] { return nodeClientText == nodeResponse.text; }));

    server.close(1);
    client.close();
    server.close();

    // sendData() propagates the real send result, not just the dispatch:
    // 0 when the send actually failed.
    TestPackage failPkg;
    failPkg.text = QStringLiteral("fail");
    // Unknown server session.
    QCOMPARE(server.sendData(&failPkg, 9999, QH::StreamChannel::Chat), 0u);
    // Neither bound nor connected: no socket, closed.
    QH::StreamUdpSocket unbound;
    QCOMPARE(unbound.sendData(&failPkg, 0, QH::StreamChannel::Chat), 0u);
    QCOMPARE(unbound.sendData(&failPkg, QH::StreamChannel::Chat), 0u);
    // Closed after a successful bind.
    QH::StreamUdpSocket tempServer;
    QVERIFY(tempServer.bind(QH::HostAddress(TEST_LOCAL_HOST, TEST_PORT + 23)));
    tempServer.close();
    QCOMPARE(tempServer.sendData(&failPkg, 1, QH::StreamChannel::Chat), 0u);
    client2Node->softDelete();
    clientNode->softDelete();
    serverNode->softDelete();
}

void relayFramingTest() {
    // Relay mode (section 3.9.5): every outgoing packet - send,
    // broadcast, ack - uses the relay version and the relay session,
    // and the sequence/cache state is keyed consistently by it.
    constexpr int port = TEST_PORT + 24;
    auto *serverNode = new QH::StreamServer();
    auto *clientNode = new QH::StreamClient();
    QH::StreamUdpSocket &server = *serverNode->udpSocket();
    QH::StreamUdpSocket &client = *clientNode->udpSocket();
    QVERIFY(serverNode->run(TEST_LOCAL_HOST, port));
    QVERIFY(clientNode->addNode(QH::HostAddress(TEST_LOCAL_HOST, port)));

    server.setRelay(true, 500);
    client.setRelay(true, 500);
    QCOMPARE(server.relayMode(), true);
    QCOMPARE(server.relaySessionId(), quint32(500));

    QByteArray serverGot;
    QObject::connect(&server, &QH::StreamUdpSocket::packetReceived,
                     [&](int, QH::StreamChannel, const QH::StreamPacket &pkt) {
                         serverGot = pkt.payload;
                     });
    QByteArray clientGot;
    quint8 clientGotVersion = 0;
    quint32 clientGotSession = 0;
    QObject::connect(&client, &QH::StreamUdpSocket::packetReceived,
                     [&](int, QH::StreamChannel, const QH::StreamPacket &pkt) {
                         clientGot = pkt.payload;
                         clientGotVersion = pkt.version;
                         clientGotSession = pkt.session;
                     });

    // The client opens the session with the relay framing.
    client.sendTo(500, QH::StreamChannel::Input, quint16(77), QByteArray("relay-open"));
    QVERIFY(waitUntil([&] { return serverGot == QByteArray("relay-open"); }));

    // The broadcast in relay mode uses the relay version and the relay
    // session, not session 0.
    server.sendBroadcast(QH::StreamChannel::Chat, quint16(55), QByteArray("relay-all"));
    QVERIFY(waitUntil([&] { return clientGot == QByteArray("relay-all"); }));
    QCOMPARE(clientGotVersion, QH::StreamPacket::RelayVersion);
    QCOMPARE(clientGotSession, quint32(500));

    // A relayed Meta send is acknowledged with the same relay-aware
    // header, and the ack drains the server's reliable cache (the cache
    // and the ack are keyed by the relay session).
    clientGot.clear();
    server.sendTo(500, QH::StreamChannel::Meta, quint16(66), QByteArray("relay-meta"));
    QVERIFY(waitUntil([&] { return clientGot == QByteArray("relay-meta"); }));
    QVERIFY(waitUntil([&] { return server.pendingReliableCount() == 0; }));
    QVERIFY(server.ackCount() >= 1);

    clientNode->softDelete();
    serverNode->softDelete();
}

void fragmentSenderIsolationTest() {
    // Two senders using the same (wire session 0, channel, seq 0) for
    // fragmented messages must not share a reassembly group.
    auto *serverNode = new QH::StreamServer();
    auto *clientANode = new QH::StreamClient();
    auto *clientBNode = new QH::StreamClient();
    QH::StreamUdpSocket &server = *serverNode->udpSocket();
    QH::StreamUdpSocket &clientA = *clientANode->udpSocket();
    QH::StreamUdpSocket &clientB = *clientBNode->udpSocket();
    QVERIFY(serverNode->run(TEST_LOCAL_HOST, TEST_PORT + 30));
    QVERIFY(clientANode->addNode(QH::HostAddress(TEST_LOCAL_HOST, TEST_PORT + 30)));
    QVERIFY(clientBNode->addNode(QH::HostAddress(TEST_LOCAL_HOST, TEST_PORT + 30)));

    QMap<int, QByteArray> received;
    QObject::connect(&server, &QH::StreamUdpSocket::packetReceived,
                     [&](int sessionId, QH::StreamChannel, const QH::StreamPacket &pkt) {
                         received[sessionId] = pkt.payload;
                     });

    const QByteArray payloadA(5000, 'a');
    const QByteArray payloadB(5000, 'b');
    clientA.sendTo(0, QH::StreamChannel::Snapshot, quint16(99), payloadA);
    clientB.sendTo(0, QH::StreamChannel::Snapshot, quint16(99), payloadB);
    QVERIFY(waitUntil([&] { return received.size() == 2; }));
    QVERIFY(received.values().contains(payloadA));
    QVERIFY(received.values().contains(payloadB));

    clientANode->softDelete();
    clientBNode->softDelete();
    serverNode->softDelete();
}

} // namespace

void threadTest() {
    // The DataSender dispatch: sockets live on their own IO threads, the
    // calls below come from the main thread and must be forwarded.
    QThread serverThread;
    QThread clientThread;
    serverThread.start();
    clientThread.start();

    {
        auto *serverNode = new QH::StreamServer(&serverThread);
        auto *clientNode = new QH::StreamClient(&clientThread);
        QH::StreamUdpSocket &server = *serverNode->udpSocket();
        QH::StreamUdpSocket &client = *clientNode->udpSocket();
        QVERIFY(serverNode->run(TEST_LOCAL_HOST, TEST_PORT + 22));
        QVERIFY(clientNode->addNode(QH::HostAddress(TEST_LOCAL_HOST, TEST_PORT + 22)));
        server.setRelay(true, 500);
        QCOMPARE(server.relayMode(), true);
        QCOMPARE(server.relaySessionId(), quint32(500));
        QVERIFY(server.localAddress().isValid());

        QByteArray serverGot;
        QObject::connect(&server, &QH::StreamUdpSocket::packetReceived,
                         [&](int, QH::StreamChannel, const QH::StreamPacket &pkt) {
                             serverGot = pkt.payload;
                         });
        client.sendTo(1, QH::StreamChannel::Input, quint16(77), QByteArray("threaded"));
        QVERIFY(waitUntil([&] { return serverGot == QByteArray("threaded"); }));

        serverNode->softDelete();
        clientNode->softDelete();
        // Nodes and their DataSender sockets are destroyed on their IO
        // threads before the threads stop.
    }
    serverThread.quit();
    clientThread.quit();
    QVERIFY(serverThread.wait(3000));
    QVERIFY(clientThread.wait(3000));
}

void StreamPacketTest::test() {
    roundTripTest();
    fragmentationTest();
    parserTest();
    socketTest();
    relayFramingTest();
    fragmentSenderIsolationTest();
    threadTest();
}
