/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#include "gameudpsocket.h"

#include <QDateTime>
#include <QMetaType>
#include <QTimer>
#include <QUdpSocket>
#include <QtEndian>

namespace QH {
namespace {

quint64 endpointKey(const HostAddress &address) {
    return (static_cast<quint64>(address.port()) << 32)
            ^ static_cast<quint64>(qHash(address));
}

void putU32be(QByteArray &data, int offset, quint32 value) {
    qToBigEndian<quint32>(value, reinterpret_cast<quint8 *>(data.data() + offset));
}

quint32 getU32be(const QByteArray &data, int offset) {
    return qFromBigEndian<quint32>(reinterpret_cast<const quint8 *>(data.constData() + offset));
}

} // namespace

// Out-of-line definitions of the static constexpr members, for the same
// Windows Q_DECL_IMPORT reason as in gamepacket.cpp: an odr-use in a
// consumer TU needs a real definition exported from libHeart.
constexpr int GameUdpSocket::kMaxRetransmits;
constexpr int GameUdpSocket::kRetransmitIntervalMs;
constexpr int GameUdpSocket::kReliableCacheSize;

quint64 GameUdpSocket::pendingKey(const HostAddress &destination, quint32 seq, quint32 session) {
    return endpointKey(destination) ^ (static_cast<quint64>(seq) << 32)
            ^ (static_cast<quint64>(session) << 16);
}

quint64 GameUdpSocket::sessionChannelKey(quint32 session, GameChannel ch) {
    return (static_cast<quint64>(session) << 8) | static_cast<quint64>(ch);
}

GameUdpSocket::GameUdpSocket(QThread *thread) : QObject() {
    qRegisterMetaType<GamePacket>();
    qRegisterMetaType<GameCloseReason>();
    qRegisterMetaType<HostAddress>();
    if (thread && thread != QThread::currentThread()) {
        moveToThread(thread);
    }
}

GameUdpSocket::~GameUdpSocket() {
    if (QThread::currentThread() == thread()) {
        closeImpl();
    } else {
        QMetaObject::invokeMethod(this,
                                  static_cast<void (GameUdpSocket::*)()>(&GameUdpSocket::closeImpl),
                                  Qt::BlockingQueuedConnection);
    }
}

bool GameUdpSocket::bind(const HostAddress &endpoint) {
    bool result = false;
    if (QThread::currentThread() == thread()) {
        bindImpl(endpoint);
        result = !_closed && _serverMode;
    } else {
        QMetaObject::invokeMethod(this, [&result, this, endpoint] {
            bindImpl(endpoint);
            result = !_closed && _serverMode;
        }, Qt::BlockingQueuedConnection);
    }
    return result;
}

bool GameUdpSocket::connectTo(const HostAddress &endpoint) {
    bool result = false;
    if (QThread::currentThread() == thread()) {
        connectToImpl(endpoint);
        result = !_closed && !_serverMode && _hasPeer;
    } else {
        QMetaObject::invokeMethod(this, [&result, this, endpoint] {
            connectToImpl(endpoint);
            result = !_closed && !_serverMode && _hasPeer;
        }, Qt::BlockingQueuedConnection);
    }
    return result;
}

void GameUdpSocket::sendTo(int sessionId, GameChannel ch, const QByteArray &payload) {
    sendTo(sessionId, ch, quint16(0), payload);
}

void GameUdpSocket::sendTo(int sessionId, GameChannel ch, quint16 cmd,
                           const QByteArray &payload) {
    if (QThread::currentThread() == thread()) {
        sendToImpl(sessionId, ch, cmd, payload);
    } else {
        QMetaObject::invokeMethod(this, [this, sessionId, ch, cmd, payload] {
            sendToImpl(sessionId, ch, cmd, payload);
        }, Qt::QueuedConnection);
    }
}

void GameUdpSocket::sendBroadcast(GameChannel ch, const QByteArray &payload) {
    sendBroadcast(ch, quint16(0), payload);
}

void GameUdpSocket::sendBroadcast(GameChannel ch, quint16 cmd, const QByteArray &payload) {
    if (QThread::currentThread() == thread()) {
        sendBroadcastImpl(ch, cmd, payload);
    } else {
        QMetaObject::invokeMethod(this, [this, ch, cmd, payload] {
            sendBroadcastImpl(ch, cmd, payload);
        }, Qt::QueuedConnection);
    }
}

void GameUdpSocket::close(int sessionId) {
    if (QThread::currentThread() == thread()) {
        closeImpl(sessionId);
    } else {
        QMetaObject::invokeMethod(this, [this, sessionId] {
            closeImpl(sessionId);
        }, Qt::QueuedConnection);
    }
}

void GameUdpSocket::close() {
    if (QThread::currentThread() == thread()) {
        closeImpl();
    } else {
        QMetaObject::invokeMethod(this,
                                  static_cast<void (GameUdpSocket::*)()>(&GameUdpSocket::closeImpl),
                                  Qt::QueuedConnection);
    }
}

void GameUdpSocket::setRelay(bool relayMode, quint32 relaySessionId) {
    if (QThread::currentThread() == thread()) {
        setRelayImpl(relayMode, relaySessionId);
    } else {
        QMetaObject::invokeMethod(this, [this, relayMode, relaySessionId] {
            setRelayImpl(relayMode, relaySessionId);
        }, Qt::QueuedConnection);
    }
}

void GameUdpSocket::setLocalSessionId(int sessionId) {
    if (QThread::currentThread() == thread()) {
        setLocalSessionIdImpl(sessionId);
    } else {
        QMetaObject::invokeMethod(this, [this, sessionId] {
            setLocalSessionIdImpl(sessionId);
        }, Qt::QueuedConnection);
    }
}

HostAddress GameUdpSocket::localAddress() const {
    if (_socket) {
        return HostAddress(_socket->localAddress(), _socket->localPort());
    }
    return HostAddress();
}

void GameUdpSocket::bindImpl(const HostAddress &endpoint) {
    if (!_socket) {
        _socket = new QUdpSocket(this);
        connect(_socket, &QUdpSocket::readyRead, this, &GameUdpSocket::onReadyRead);
    }
    if (!_socket->bind(endpoint, endpoint.port())) {
        ++_dropped;
        return;
    }
    _serverMode = true;
    _closed = false;
    if (!_retransmitTimer) {
        _retransmitTimer = new QTimer(this);
        _retransmitTimer->setInterval(kRetransmitIntervalMs);
        connect(_retransmitTimer, &QTimer::timeout, this, &GameUdpSocket::onRetransmitTick);
    }
    if (!_retransmitTimer->isActive()) {
        _retransmitTimer->start();
    }
}

void GameUdpSocket::connectToImpl(const HostAddress &endpoint) {
    if (!_socket) {
        _socket = new QUdpSocket(this);
        connect(_socket, &QUdpSocket::readyRead, this, &GameUdpSocket::onReadyRead);
    }
    _peer = endpoint;
    _hasPeer = true;
    _serverMode = false;
    _closed = false;
    if (!_retransmitTimer) {
        _retransmitTimer = new QTimer(this);
        _retransmitTimer->setInterval(kRetransmitIntervalMs);
        connect(_retransmitTimer, &QTimer::timeout, this, &GameUdpSocket::onRetransmitTick);
    }
    if (!_retransmitTimer->isActive()) {
        _retransmitTimer->start();
    }
}

void GameUdpSocket::setRelayImpl(bool relayMode, quint32 relaySessionId) {
    _relayMode = relayMode;
    _relaySessionId = relaySessionId;
}

void GameUdpSocket::setLocalSessionIdImpl(int sessionId) {
    _localSessionId = sessionId > 0 ? sessionId : 1;
}

void GameUdpSocket::sendToImpl(int sessionId, GameChannel ch, quint16 cmd,
                               const QByteArray &payload) {
    if (_closed || !_socket) {
        return;
    }
    HostAddress destination;
    quint32 wireSession = static_cast<quint32>(sessionId);
    if (_serverMode) {
        if (!_sessionToEndpoint.contains(sessionId)) {
            return;
        }
        destination = _sessionToEndpoint.value(sessionId);
    } else {
        if (!_hasPeer) {
            return;
        }
        destination = _peer;
        wireSession = static_cast<quint32>(_localSessionId);
    }
    if (_relayMode) {
        wireSession = _relaySessionId;
    }
    GamePacket packet;
    packet.version = _relayMode ? GamePacket::RelayVersion : GamePacket::Version;
    packet.channel = static_cast<quint8>(ch);
    packet.session = wireSession;
    packet.cmd = cmd;
    packet.payload = payload;
    packet.seq = _sendSeq.value(sessionChannelKey(wireSession, ch), 0);
    ++_sendSeq[sessionChannelKey(wireSession, ch)];
    if (ch == GameChannel::Meta) {
        ReliableEntry entry;
        entry.packet = packet;
        entry.destination = destination;
        entry.deadlineMs = QDateTime::currentMSecsSinceEpoch() + kRetransmitIntervalMs;
        cacheReliable(pendingKey(destination, packet.seq, wireSession), entry);
    }
    sendDatagrams(packet, destination);
}

void GameUdpSocket::sendBroadcastImpl(GameChannel ch, quint16 cmd, const QByteArray &payload) {
    if (_closed || !_socket || !_serverMode) {
        return;
    }
    const QVector<HostAddress> destinations = _sessionToEndpoint.values();
    for (const HostAddress &destination : destinations) {
        GamePacket packet;
        packet.version = _relayMode ? GamePacket::RelayVersion : GamePacket::Version;
        packet.channel = static_cast<quint8>(ch);
        packet.session = 0; // broadcast
        packet.cmd = cmd;
        packet.payload = payload;
        packet.seq = _sendSeq.value(sessionChannelKey(0, ch), 0);
        ++_sendSeq[sessionChannelKey(0, ch)];
        if (ch == GameChannel::Meta) {
            ReliableEntry entry;
            entry.packet = packet;
            entry.destination = destination;
            entry.deadlineMs = QDateTime::currentMSecsSinceEpoch() + kRetransmitIntervalMs;
            cacheReliable(pendingKey(destination, packet.seq, 0), entry);
        }
        sendDatagrams(packet, destination);
    }
}


void GameUdpSocket::cacheReliable(const quint64 key, const ReliableEntry &entry) {
    uncacheReliable(key);
    _reliableCache.insert(key, entry);
    _reliableOrder.push_back(key);
    while (_reliableCache.size() > kReliableCacheSize) {
        const quint64 oldest = _reliableOrder.front();
        _reliableOrder.pop_front();
        _reliableCache.remove(oldest);
    }
}

void GameUdpSocket::uncacheReliable(const quint64 key) {
    if (_reliableCache.remove(key) == 0) {
        return;
    }
    _reliableOrder.remove(key);
}

bool GameUdpSocket::sendDatagrams(const GamePacket &packet, const HostAddress &destination) {
    const QVector<GamePacket> fragments = GamePacket::split(packet);
    if (fragments.isEmpty()) {
        ++_dropped;
        return false;
    }
    for (const GamePacket &fragment : fragments) {
        QByteArray datagram;
        if (!fragment.toBytes(datagram)
                || _socket->writeDatagram(datagram, destination, destination.port()) < 0) {
            ++_dropped;
            return false;
        }
    }
    return true;
}

void GameUdpSocket::sendAck(const HostAddress &to, quint32 ackedSeq, quint32 session) {
    if (!_socket || _closed) {
        return;
    }
    GamePacket ack;
    ack.version = GamePacket::Version;
    ack.channel = static_cast<quint8>(GameChannel::Meta);
    ack.session = session;
    ack.cmd = GamePacket::AckCmd;
    ack.payload = QByteArray(4, '\0');
    putU32be(ack.payload, 0, ackedSeq);
    ack.seq = _sendSeq.value(sessionChannelKey(session, GameChannel::Meta), 0);
    ++_sendSeq[sessionChannelKey(session, GameChannel::Meta)];
    sendDatagrams(ack, to);
}

void GameUdpSocket::onRetransmitTick() {
    if (_closed || _reliableCache.isEmpty()) {
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QVector<quint64> expired;
    for (auto it = _reliableCache.begin(); it != _reliableCache.end(); ++it) {
        if (it.value().deadlineMs <= now) {
            if (it.value().retransmitsDone < kMaxRetransmits) {
                ReliableEntry &entry = it.value();
                ++entry.retransmitsDone;
                entry.deadlineMs = now + kRetransmitIntervalMs;
                ++_retransmits;
                sendDatagrams(entry.packet, entry.destination);
            } else {
                expired.append(it.key());
            }
        }
    }
    for (const quint64 key : expired) {
        uncacheReliable(key);
        ++_dropped; // gave up after the initial send + kMaxRetransmits
    }
}

void GameUdpSocket::closeImpl(int sessionId) {
    if (!_sessionToEndpoint.contains(sessionId)) {
        return;
    }
    _endpointToSession.remove(endpointKey(_sessionToEndpoint.take(sessionId)));
    emit sessionClosed(sessionId, GameCloseReason::Local);
}

void GameUdpSocket::closeImpl() {
    if (_closed) {
        return;
    }
    _closed = true;
    if (_retransmitTimer && _retransmitTimer->isActive()) {
        _retransmitTimer->stop();
    }
    if (_socket) {
        _socket->close();
    }
    const QVector<int> sessions = _sessionToEndpoint.keys();
    _sessionToEndpoint.clear();
    _endpointToSession.clear();
    _reliableCache.clear();
    _reliableOrder.clear();
    _pendingFragments.clear();
    for (int sessionId : sessions) {
        emit sessionClosed(sessionId, GameCloseReason::Local);
    }
}


void GameUdpSocket::onReadyRead() {
    if (!_socket) {
        return;
    }
    while (_socket->hasPendingDatagrams()) {
        QHostAddress sender;
        quint16 senderPort = 0;
        QByteArray datagram;
        datagram.resize(static_cast<int>(_socket->pendingDatagramSize()));
        if (_socket->readDatagram(datagram.data(), datagram.size(), &sender, &senderPort) < 0) {
            break;
        }
        GamePacket packet;
        if (!packet.fromBytes(datagram)) {
            ++_dropped; // bad magic / version / CRC — dropped silently
            continue;
        }
        const HostAddress from(sender, senderPort);
        if (packet.cmd == GamePacket::AckCmd
                && packet.channel == static_cast<quint8>(GameChannel::Meta)
                && packet.payload.size() == 4) {
            const quint32 ackedSeq = getU32be(packet.payload, 0);
            uncacheReliable(pendingKey(from, ackedSeq, packet.session));
            ++_acks;
            continue;
        }
        dispatchReceived(packet, from);
    }
}

void GameUdpSocket::bufferFragment(const GamePacket &pkt, const HostAddress &from) {
    const quint64 key = (static_cast<quint64>(pkt.session) << 40)
            | (static_cast<quint64>(pkt.channel) << 32) | pkt.seq;
    FragmentGroup &group = _pendingFragments[key];
    if (group.parts.isEmpty()) {
        group.sender = from;
        if (_pendingFragments.size() > 64) {
            _pendingFragments.erase(_pendingFragments.begin());
        }
    }
    if (pkt.isLastFragment()) {
        group.haveLast = true;
        group.lastIndex = pkt.fragmentIndex();
    }
    group.parts.insert(pkt.fragmentIndex(), pkt.payload);
    if (!group.haveLast
            || static_cast<int>(group.parts.size()) < static_cast<int>(group.lastIndex) + 1) {
        return;
    }
    QVector<GamePacket> fragments;
    fragments.reserve(group.parts.size());
    GamePacket first = pkt;
    for (quint16 index = 0; index <= group.lastIndex; ++index) {
        GamePacket fragment = first;
        fragment.payload = group.parts.value(index);
        fragment._fragmentIndex = index;
        fragment._isFragment = true;
        fragment._isLastFragment = (index == group.lastIndex);
        fragments.append(fragment);
    }
    const HostAddress sender = group.sender;
    _pendingFragments.remove(key);
    GamePacket whole;
    if (!GamePacket::reassemble(fragments, whole)) {
        ++_dropped;
        return;
    }
    dispatchReceived(whole, sender);
}

void GameUdpSocket::dispatchReceived(const GamePacket &pkt, const HostAddress &from) {
    if (pkt.isFragment()) {
        bufferFragment(pkt, from);
        return;
    }
    const GameChannel ch = static_cast<GameChannel>(pkt.channel);
    // Ack every (complete) Meta packet, even a retransmitted duplicate.
    if (ch == GameChannel::Meta) {
        sendAck(from, pkt.seq, pkt.session);
    }
    // In-order, latest-wins: drop duplicates / late sequence numbers.
    const quint64 seqKey = sessionChannelKey(pkt.session, ch);
    if (_lastReceivedSeq.contains(seqKey) && pkt.seq <= _lastReceivedSeq.value(seqKey)) {
        return;
    }
    if (_serverMode && pkt.session != 0) {
        // A session id claimed by a different endpoint is not ours.
        const auto known = _sessionToEndpoint.constFind(static_cast<int>(pkt.session));
        if (known != _sessionToEndpoint.constEnd() && known.value() != from) {
            ++_dropped;
            return;
        }
    }
    _lastReceivedSeq[seqKey] = pkt.seq;
    if (_serverMode && !_endpointToSession.contains(endpointKey(from))) {
        int sessionId = static_cast<int>(pkt.session);
        if (sessionId == 0 || _sessionToEndpoint.contains(sessionId)) {
            sessionId = _nextSessionId++;
            while (_sessionToEndpoint.contains(sessionId)) {
                sessionId = _nextSessionId++;
            }
        }
        _endpointToSession.insert(endpointKey(from), sessionId);
        _sessionToEndpoint.insert(sessionId, from);
        emit sessionOpened(sessionId, from);
    }
    emit packetReceived(static_cast<int>(pkt.session), ch, pkt);
}

} // namespace QH

