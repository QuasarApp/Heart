/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#include "streamudpsocket.h"

#include <abstractdata.h>
#include <multiversiondata.h>
#include <package.h>

#include <QDateTime>
#include <QTimer>
#include <QUdpSocket>
#include <QtEndian>

namespace QH {
namespace {

void putU32be(QByteArray &data, int offset, quint32 value) {
    qToBigEndian<quint32>(value, reinterpret_cast<quint8 *>(data.data() + offset));
}

quint32 getU32be(const QByteArray &data, int offset) {
    return qFromBigEndian<quint32>(reinterpret_cast<const quint8 *>(data.constData() + offset));
}

/// Convert @a data to a Heart Package, like AbstractNode::sendData() does
/// with AbstractData::toPackage(). The TCP path negotiates a DistVersion
/// with the destination node first; the UDP path has no version exchange,
/// so a MultiversionData is sent at its own latest supported version
/// (packageVersion()) - its magic-tagged payload is auto-detected by
/// MultiversionData::fromStream() on the receiving side. Using the empty
/// DistVersion{} here would force version 0 and silently drop the payload
/// of every package whose serializers start above 0.
bool toStreamPackage(const PKG::AbstractData *data, Package &package) {
    if (const auto *multi = dynamic_cast<const PKG::MultiversionData *>(data)) {
        return data->toPackage(package, multi->packageVersion());
    }

    return data->toPackage(package, DistVersion{});
}

} // namespace

// Out-of-line definitions of the static constexpr members, for the same
// Windows Q_DECL_IMPORT reason as in streampacket.cpp: an odr-use in a
// consumer TU needs a real definition exported from libHeart.
constexpr int StreamUdpSocket::kMaxRetransmits;
constexpr int StreamUdpSocket::kRetransmitIntervalMs;
constexpr int StreamUdpSocket::kReliableCacheSize;
constexpr int StreamUdpSocket::kMaxFragmentGroups;
constexpr int StreamUdpSocket::kFragmentTimeoutMs;
constexpr int StreamUdpSocket::kMaxReassemblyBytes;

uint qHash(const StreamUdpSocket::ReliableKey &key) {
    return qHash(key.destination.toString())
            ^ ::qHash(key.seq) ^ (::qHash(key.session) * 2654435761u);
}

uint qHash(const StreamUdpSocket::FragmentKey &key) {
    return qHash(key.sender) ^ ::qHash(key.session)
            ^ (::qHash(key.channel) * 2654435761u) ^ (::qHash(key.seq) * 40503u);
}

bool StreamUdpSocket::ReliableKey::operator==(const ReliableKey &other) const {
    return destination == other.destination && seq == other.seq
            && session == other.session;
}

bool StreamUdpSocket::FragmentKey::operator==(const FragmentKey &other) const {
    return sender == other.sender && session == other.session
            && channel == other.channel && seq == other.seq;
}

QString StreamUdpSocket::endpointKey(const HostAddress &address) {
    return address.toString();
}

quint64 StreamUdpSocket::droppedCount() const {
    return _dropped.load();
}

quint64 StreamUdpSocket::retransmitCount() const {
    return _retransmits.load();
}

quint64 StreamUdpSocket::ackCount() const {
    return _acks.load();
}

int StreamUdpSocket::pendingReliableCount() const {
    return _pendingReliable.load();
}

quint64 StreamUdpSocket::sessionChannelKey(quint32 session, StreamChannel ch) {
    // channel is a StreamChannel (<= 3), so packing it in the low byte
    // is exact: the key is a bijection over (session, channel).
    return (static_cast<quint64>(session) << 8) | static_cast<quint64>(ch);
}

StreamUdpSocket::StreamUdpSocket(QThread *thread) : DataSender(thread) {
    qRegisterMetaType<StreamPacket>();
    qRegisterMetaType<StreamChannel>();
    qRegisterMetaType<StreamCloseReason>();
    qRegisterMetaType<HostAddress>();
}

StreamUdpSocket::~StreamUdpSocket() {
    // Close on the owning thread when it is still running; Async::
    // asyncLauncher() executes directly when already on that thread
    // and returns false (leaving the socket for the thread's teardown)
    // when the thread has stopped.
    asyncLauncher([this]() {
        closeImpl();
        return true;
    }, true);
}

bool StreamUdpSocket::bind(const HostAddress &endpoint) {
    return asyncLauncher([this, endpoint]() {
        return bindImpl(endpoint);
    }, true);
}

bool StreamUdpSocket::connectTo(const HostAddress &endpoint) {
    return asyncLauncher([this, endpoint]() {
        return connectToImpl(endpoint);
    }, true);
}

void StreamUdpSocket::sendTo(int sessionId, StreamChannel ch, const QByteArray &payload) {
    sendTo(sessionId, ch, quint16(0), payload);
}

void StreamUdpSocket::sendTo(int sessionId, StreamChannel ch, quint16 cmd,
                           const QByteArray &payload) {
    asyncLauncher([this, sessionId, ch, cmd, payload]() {
        return sendToImpl(sessionId, ch, cmd, payload);
    });
}

void StreamUdpSocket::sendBroadcast(StreamChannel ch, const QByteArray &payload) {
    sendBroadcast(ch, quint16(0), payload);
}

void StreamUdpSocket::sendBroadcast(StreamChannel ch, quint16 cmd, const QByteArray &payload) {
    asyncLauncher([this, ch, cmd, payload]() {
        return sendBroadcastImpl(ch, cmd, payload);
    });
}

unsigned int StreamUdpSocket::sendData(const PKG::AbstractData *data, int sessionId, StreamChannel ch) {
    if (!data) {
        return 0;
    }
    // Same conversion as AbstractNode::sendData(): toPackage() fills
    // the Heart Package header and hash from the AbstractData.
    Package package;
    if (!toStreamPackage(data, package)) {
        return 0;
    }
    return sendPackage(package, sessionId, ch);
}

unsigned int StreamUdpSocket::sendData(const PKG::AbstractData *data, StreamChannel ch) {
    if (!data) {
        return 0;
    }
    Package package;
    if (!toStreamPackage(data, package)) {
        return 0;
    }
    return sendPackage(package, ch);
}

unsigned int StreamUdpSocket::sendPackage(const Package &package, int sessionId,
                                         StreamChannel ch) {
    // The job result is the real send result: a closed socket, an
    // unknown session or a failed writeDatagram() reports 0, not the
    // hash of a package that never went out.
    return asyncLauncher([this, sessionId, ch, package]() {
        return sendToImpl(sessionId, ch, package.hdr.command, package.data);
    }, true) ? package.hdr.hash : 0u;
}

unsigned int StreamUdpSocket::sendPackage(const Package &package, StreamChannel ch) {
    return asyncLauncher([this, ch, package]() {
        return sendBroadcastImpl(ch, package.hdr.command, package.data);
    }, true) ? package.hdr.hash : 0u;
}

void StreamUdpSocket::close(int sessionId) {
    asyncLauncher([this, sessionId]() {
        closeImpl(sessionId);
        return true;
    });
}

void StreamUdpSocket::close() {
    asyncLauncher([this]() {
        closeImpl();
        return true;
    });
}

void StreamUdpSocket::setRelay(bool relayMode, quint32 relaySessionId) {
    asyncLauncher([this, relayMode, relaySessionId]() {
        setRelayImpl(relayMode, relaySessionId);
        return true;
    });
}

// The state-reading getters run on the owner thread: the mutable
// state (the relay flags, the QUdpSocket object) is only touched
// there. asyncLauncher() executes the job directly when the caller is
// already on the owner thread (or there is no thread at all), so this
// never deadlocks; a failed dispatch leaves the default value.
bool StreamUdpSocket::relayMode() const {
    bool result = false;
    asyncLauncher([this, &result]() {
        result = _relayMode;
        return true;
    }, true);
    return result;
}

quint32 StreamUdpSocket::relaySessionId() const {
    quint32 result = 0;
    asyncLauncher([this, &result]() {
        result = _relaySessionId;
        return true;
    }, true);
    return result;
}

HostAddress StreamUdpSocket::localAddress() const {
    HostAddress result;
    asyncLauncher([this, &result]() {
        if (_socket) {
            result = HostAddress(_socket->localAddress(), _socket->localPort());
        } else {
            result = HostAddress();
        }
        return true;
    }, true);
    return result;
}

void StreamUdpSocket::ensureSocket() {
    if (!_socket) {
        _socket = new QUdpSocket(this);
        connect(_socket, &QUdpSocket::readyRead, this, &StreamUdpSocket::onReadyRead);
    }
}

void StreamUdpSocket::ensureRetransmitTimer() {
    if (!_retransmitTimer) {
        _retransmitTimer = new QTimer(this);
        _retransmitTimer->setInterval(kRetransmitIntervalMs);
        connect(_retransmitTimer, &QTimer::timeout, this, &StreamUdpSocket::onRetransmitTick);
    }
    if (!_retransmitTimer->isActive()) {
        _retransmitTimer->start();
    }
}

bool StreamUdpSocket::bindImpl(const HostAddress &endpoint) {
    ensureSocket();
    if (!_socket->bind(endpoint, endpoint.port())) {
        ++_dropped;
        return false;
    }
    _serverMode = true;
    _closed = false;
    ensureRetransmitTimer();
    return true;
}

bool StreamUdpSocket::connectToImpl(const HostAddress &endpoint) {
    ensureSocket();
    if (_socket->state() != QAbstractSocket::BoundState
            && !_socket->bind(QHostAddress::Any, 0)) {
        ++_dropped;
        return false;
    }
    _peer = endpoint;
    _hasPeer = true;
    _serverMode = false;
    _closed = false;
    ensureRetransmitTimer();
    return true;
}

void StreamUdpSocket::setRelayImpl(bool relayMode, quint32 relaySessionId) {
    _relayMode = relayMode;
    _relaySessionId = relaySessionId;
}

void StreamUdpSocket::applyFraming(StreamPacket &packet) const {
    // The single place the wire header is finalized. In relay mode every
    // outgoing packet (send, broadcast, ack, retransmit) carries version
    // 2 and the relay session, so the sequence numbers and the reliable
    // cache keys - which use the packet's final session - stay consistent.
    if (_relayMode) {
        packet.version = StreamPacket::RelayVersion;
        packet.session = _relaySessionId;
    } else {
        packet.version = StreamPacket::Version;
    }
}

bool StreamUdpSocket::sendToImpl(int sessionId, StreamChannel ch, quint16 cmd,
                                 const QByteArray &payload) {
    if (_closed || !_socket) {
        return false;
    }
    HostAddress destination;
    if (_serverMode) {
        if (!_sessionToEndpoint.contains(sessionId)) {
            return false;
        }
        destination = _sessionToEndpoint.value(sessionId);
    } else {
        if (!_hasPeer) {
            return false;
        }
        // Client side: the explicit @a sessionId is the wire session id
        // (0 lets the server allocate one on first contact).
        destination = _peer;
    }
    StreamPacket packet;
    packet.channel = static_cast<quint8>(ch);
    packet.session = static_cast<quint32>(sessionId);
    packet.payloadCommand = cmd;
    packet.payload = payload;
    applyFraming(packet); // version + the relay session in relay mode
    // The sequence and the reliable cache are keyed by the final wire
    // session (the relay session in relay mode).
    packet.seq = _sendSeq.value(sessionChannelKey(packet.session, ch), 0);
    ++_sendSeq[sessionChannelKey(packet.session, ch)];
    if (ch == StreamChannel::Meta) {
        ReliableEntry entry;
        entry.packet = packet;
        entry.destination = destination;
        entry.deadlineMs = QDateTime::currentMSecsSinceEpoch() + kRetransmitIntervalMs;
        cacheReliable(ReliableKey{destination, packet.seq, packet.session}, entry);
    }
    return sendDatagrams(packet, destination);
}

bool StreamUdpSocket::sendBroadcastImpl(StreamChannel ch, quint16 cmd, const QByteArray &payload) {
    if (_closed || !_socket || !_serverMode) {
        return false;
    }
    const QVector<HostAddress> destinations = _sessionToEndpoint.values();
    if (destinations.isEmpty()) {
        return false; // nothing to broadcast to
    }
    bool allSent = true;
    for (const HostAddress &destination : destinations) {
        StreamPacket packet;
        packet.channel = static_cast<quint8>(ch);
        packet.session = 0; // broadcast; applyFraming() rewrites it in relay mode
        packet.payloadCommand = cmd;
        packet.payload = payload;
        applyFraming(packet);
        // The broadcast sequence and cache use the final wire session
        // too: in relay mode it is the relay session, not 0.
        packet.seq = _sendSeq.value(sessionChannelKey(packet.session, ch), 0);
        ++_sendSeq[sessionChannelKey(packet.session, ch)];
        if (ch == StreamChannel::Meta) {
            ReliableEntry entry;
            entry.packet = packet;
            entry.destination = destination;
            entry.deadlineMs = QDateTime::currentMSecsSinceEpoch() + kRetransmitIntervalMs;
            cacheReliable(ReliableKey{destination, packet.seq, packet.session}, entry);
        }
        if (!sendDatagrams(packet, destination)) {
            allSent = false;
        }
    }
    return allSent;
}

void StreamUdpSocket::cacheReliable(const ReliableKey &key, const ReliableEntry &entry) {
    const bool isNew = !_reliableCache.contains(key);
    uncacheReliable(key);
    _reliableCache.insert(key, entry);
    _reliableOrder.push_back(key);
    if (isNew) {
        ++_pendingReliable;
    }
    while (_reliableCache.size() > kReliableCacheSize) {
        // uncacheReliable() removes the key from both the cache and the
        // LRU order (the front entry is the oldest).
        uncacheReliable(_reliableOrder.front());
    }
}

void StreamUdpSocket::uncacheReliable(const ReliableKey &key) {
    if (_reliableCache.remove(key) == 0) {
        return;
    }
    _reliableOrder.remove(key);
    --_pendingReliable;
}

bool StreamUdpSocket::sendDatagrams(const StreamPacket &packet, const HostAddress &destination) {
    const QVector<StreamPacket> fragments = StreamPacket::split(packet);
    if (fragments.isEmpty()) {
        ++_dropped;
        return false;
    }
    for (const StreamPacket &fragment : fragments) {
        const QByteArray datagram = fragment.toBytes(); // StreamBase::toBytes()
        if (datagram.isEmpty()
                || !DataSender::sendDatagram(datagram, _socket, destination, true)) {
            ++_dropped;
            return false;
        }
    }
    return true;
}

void StreamUdpSocket::sendAck(const HostAddress &to, quint32 ackedSeq, quint32 session) {
    if (!_socket || _closed) {
        return;
    }
    StreamPacket ack;
    ack.channel = static_cast<quint8>(StreamChannel::Meta);
    ack.session = session;
    ack.payloadCommand = StreamPacket::AckCmd;
    ack.payload = QByteArray(4, '\0');
    putU32be(ack.payload, 0, ackedSeq);
    // The ack uses the same relay-aware header as normal sends: version 2
    // and the relay session in relay mode, so the peer matches it against
    // its reliable cache (keyed by the wire session it sent).
    applyFraming(ack);
    ack.seq = _sendSeq.value(sessionChannelKey(ack.session, StreamChannel::Meta), 0);
    ++_sendSeq[sessionChannelKey(ack.session, StreamChannel::Meta)];
    sendDatagrams(ack, to);
}

void StreamUdpSocket::onRetransmitTick() {
    if (_closed || _reliableCache.isEmpty()) {
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QVector<ReliableKey> expired;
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
    for (const ReliableKey &key : expired) {
        uncacheReliable(key);
        ++_dropped; // gave up after the initial send + kMaxRetransmits
    }
}

void StreamUdpSocket::closeImpl(int sessionId) {
    const auto it = _sessionToEndpoint.constFind(sessionId);
    if (it == _sessionToEndpoint.constEnd()) {
        return;
    }
    const HostAddress endpoint = it.value();
    _endpointToSession.remove(endpointKey(endpoint));
    _sessionToEndpoint.erase(it);
    // Purge the closed session's state: pending retransmits must not keep
    // hitting a dead endpoint, and a re-opened endpoint must not be
    // dropped as a stale sequence number.
    // Reliable entries are keyed by wire session (the relay id in relay
    // mode), so match on the destination endpoint as well.
    for (auto rit = _reliableCache.begin(); rit != _reliableCache.end();) {
        if (rit.key().session == static_cast<quint32>(sessionId)
                || rit.key().destination == endpoint) {
            const ReliableKey key = rit.key();
            ++rit;
            uncacheReliable(key);
        } else {
            ++rit;
        }
    }
    // Drop this endpoint's partially reassembled messages.
    for (auto fit = _pendingFragments.begin(); fit != _pendingFragments.end();) {
        if (fit.key().sender == endpointKey(endpoint)) {
            fit = _pendingFragments.erase(fit);
        } else {
            ++fit;
        }
    }
    const QString endpointPrefix = endpointKey(endpoint) + '/';
    for (auto sit = _lastReceivedSeq.begin(); sit != _lastReceivedSeq.end();) {
        if (sit.key().startsWith(endpointPrefix)) {
            sit = _lastReceivedSeq.erase(sit);
        } else {
            ++sit;
        }
    }
    emit sessionClosed(sessionId, StreamCloseReason::Local);
}

void StreamUdpSocket::closeImpl() {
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
    _pendingReliable = 0;
    _pendingFragments.clear();
    for (int sessionId : sessions) {
        emit sessionClosed(sessionId, StreamCloseReason::Local);
    }
}

void StreamUdpSocket::onReadyRead() {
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
        StreamPacket packet;
        if (!packet.fromBytes(datagram)) {
            ++_dropped; // bad magic / version / channel / CRC - dropped silently
            continue;
        }
        const HostAddress from(sender, senderPort);
        // Every datagram, including ACKs and fragments, passes through the
        // same session validation in dispatchReceived().
        dispatchReceived(packet, from);
    }
}

void StreamUdpSocket::bufferFragment(const StreamPacket &pkt, const HostAddress &from) {
    const FragmentKey key{endpointKey(from), pkt.session, pkt.channel, pkt.seq};
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!_pendingFragments.contains(key)) {
        // Inactivity eviction: a group that received no fragment for
        // kFragmentTimeoutMs is dropped, so a sender that varies its
        // sequence numbers cannot pin the table forever.
        for (auto it = _pendingFragments.begin(); it != _pendingFragments.end();) {
            if (now - it.value().lastUpdateMs > kFragmentTimeoutMs) {
                it = _pendingFragments.erase(it);
            } else {
                ++it;
            }
        }
        // Bound the table: evict the least recently updated group,
        // never the new one.
        while (_pendingFragments.size() >= kMaxFragmentGroups) {
            auto oldest = _pendingFragments.begin();
            for (auto it = _pendingFragments.begin(); it != _pendingFragments.end(); ++it) {
                if (it.value().lastUpdateMs < oldest.value().lastUpdateMs) {
                    oldest = it;
                }
            }
            _pendingFragments.erase(oldest);
        }
    }
    FragmentGroup &group = _pendingFragments[key];
    if (group.parts.isEmpty() && !group.haveLast) {
        group.sender = from;
        group.first = pkt;
    }
    group.lastUpdateMs = now;
    // Per-group resource bounds: one remote sender must not be able to
    // grow a single group (or the whole table) without limit. A fragment
    // over either bound drops the entire group - the memory bound is
    // what matters, the sender can retransmit smaller messages.
    const auto existing = group.parts.constFind(pkt.fragmentIndex());
    if (existing != group.parts.constEnd()) {
        group.totalBytes -= static_cast<quint64>(existing.value().size());
    } else if (group.parts.size() >= static_cast<int>(StreamPacket::maxFragmentCount())
               || group.totalBytes + static_cast<quint64>(pkt.payload.size())
                          > static_cast<quint64>(kMaxReassemblyBytes)) {
        _pendingFragments.remove(key);
        ++_dropped;
        return;
    }
    if (pkt.isLastFragment()) {
        group.haveLast = true;
        group.lastIndex = pkt.fragmentIndex();
    }
    group.parts.insert(pkt.fragmentIndex(), pkt.payload);
    group.totalBytes += static_cast<quint64>(pkt.payload.size());
    // Complete only when every index 0..lastIndex is present exactly:
    // a stray fragment with an index above lastIndex must not mask a
    // missing one (parts.size() alone cannot tell the two apart).
    if (!group.haveLast
            || static_cast<int>(group.parts.size()) != static_cast<int>(group.lastIndex) + 1) {
        return;
    }
    for (quint16 index = 0; index <= group.lastIndex; ++index) {
        if (!group.parts.contains(index)) {
            return;
        }
    }
    QVector<StreamPacket> fragments;
    fragments.reserve(group.parts.size());
    for (quint16 index = 0; index <= group.lastIndex; ++index) {
        StreamPacket fragment = group.first;
        fragment.payload = group.parts.value(index);
        fragment.setFragment(index, index == group.lastIndex);
        fragments.append(fragment);
    }
    const HostAddress sender = group.sender;
    _pendingFragments.remove(key);
    StreamPacket whole;
    if (!StreamPacket::reassemble(fragments, whole)) {
        ++_dropped;
        return;
    }
    dispatchReceived(whole, sender);
}

bool StreamUdpSocket::wireSessionAllowed(const StreamPacket &pkt, const HostAddress &from) const {
    if (!_serverMode) {
        return true;
    }
    const auto known = _endpointToSession.constFind(endpointKey(from));
    if (known != _endpointToSession.constEnd()) {
        // A known endpoint may use wire session 0 (unnumbered) or its own
        // effective session. Every other non-zero wire session is invalid,
        // even when no other endpoint owns it.
        return pkt.session == 0
                || pkt.session == static_cast<quint32>(known.value());
    }
    // An unknown endpoint may allocate a free non-zero session. A session
    // already owned by another endpoint must never be accepted or acked.
    return pkt.session == 0
            || !_sessionToEndpoint.contains(static_cast<int>(pkt.session));
}

void StreamUdpSocket::dispatchReceived(const StreamPacket &pkt, const HostAddress &from) {
    // Validate before ACK handling and fragment buffering: both previously
    // bypassed the known-endpoint check in dispatchReceived().
    if (!wireSessionAllowed(pkt, from)) {
        ++_dropped;
        return;
    }
    if (pkt.isFragment()) {
        bufferFragment(pkt, from);
        return;
    }
    const StreamChannel ch = static_cast<StreamChannel>(pkt.channel);
    if (pkt.payloadCommand == StreamPacket::AckCmd
            && ch == StreamChannel::Meta && pkt.payload.size() == 4) {
        const quint32 ackedSeq = getU32be(pkt.payload, 0);
        uncacheReliable(ReliableKey{from, ackedSeq, pkt.session});
        ++_acks;
        return;
    }
    // Resolve the effective session BEFORE the sequence check and the ack
    // (the sequence check itself is keyed by sender endpoint and wire
    // session - see _lastReceivedSeq). On the server the effective id is
    // the one opened for this endpoint (allocating it on first contact).
    int effectiveSession = static_cast<int>(pkt.session);
    if (_serverMode) {
        const auto known = _endpointToSession.constFind(endpointKey(from));
        if (known != _endpointToSession.constEnd()) {
            effectiveSession = known.value();
        } else {
            int sessionId = static_cast<int>(pkt.session);
            if (sessionId == 0) {
                sessionId = _nextSessionId++;
                while (_sessionToEndpoint.contains(sessionId)) {
                    sessionId = _nextSessionId++;
                }
            }
            effectiveSession = sessionId;
            _endpointToSession.insert(endpointKey(from), sessionId);
            _sessionToEndpoint.insert(sessionId, from);
            emit sessionOpened(sessionId, from);
        }
    }
    // Ack every (complete) Meta packet, even a retransmitted duplicate;
    // the ack echoes the wire session so the sender's reliable cache
    // (keyed by wire session) is drained by it.
    if (ch == StreamChannel::Meta) {
        sendAck(from, pkt.seq, pkt.session);
    }
    // In-order, latest-wins: drop duplicates / late sequence numbers.
    // Keyed by (sender endpoint, wire session, channel) - see the
    // _lastReceivedSeq declaration.
    const QString seqKey = endpointKey(from) + '/' + QString::number(pkt.session)
                           + '/' + QString::number(static_cast<unsigned int>(ch));
    if (_lastReceivedSeq.contains(seqKey) && pkt.seq <= _lastReceivedSeq.value(seqKey)) {
        return;
    }
    _lastReceivedSeq[seqKey] = pkt.seq;
    // packetReceived() and sessionOpened() always agree on the id.
    emit packetReceived(effectiveSession, ch, pkt);
}

} // namespace QH
