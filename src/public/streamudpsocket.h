/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#ifndef STREAMUDPSOCKET_H
#define STREAMUDPSOCKET_H

#include "async.h"
#include "streampacket.h"
#include "heart_global.h"
#include "hostaddress.h"

#include <QHash>
#include <QMap>
#include <QMetaType>
#include <QThread>
#include <atomic>
#include <list>

class QUdpSocket;
class QTimer;

namespace QH {
namespace PKG {
class AbstractData;
} // namespace PKG

/**
 * @brief The StreamCloseReason enum - why a StreamUdpSocket session closed.
 */
enum class StreamCloseReason : quint8 {
    PeerClosed = 0, //!< the peer closed the session cleanly
    Timeout    = 1, //!< the keepalive/ack timeout expired
    Error      = 2, //!< a socket error
    Local      = 3  //!< closed locally by this endpoint
};

/**
 * @brief The StreamUdpSocket class is the HEART UDP transport of
 *        docs/implementation-plans/04-05 (issue #272, milestone M2):
 *        `QH::StreamPacket` framing over one `QUdpSocket`, per-(session,
 *        channel) sequencing, fragmentation/reassembly, and section
 *        3.4.3 QoS - only the Meta channel is reliable (ack + <=3
 *        retransmits @50 ms, LRU-256 send cache); Snapshot/Input/Chat
 *        are fire-and-forget with in-order, latest-wins delivery.
 *
 * Threading follows the Heart `QH::Async` pattern used by DataSender
 * and AsyncLauncher: the socket lives on the caller-provided IO
 * thread and every public state-changing call is dispatched through
 * `Async::asyncLauncher()` (awaiting for the bool-returning
 * bind/connectTo, fire-and-forget for sends), so the world tick never
 * blocks on the network. With no thread, everything runs on the
 * calling thread. The state-reading getters are thread-safe: the
 * counters are atomics, and `relayMode()` / `relaySessionId()` /
 * `localAddress()` read the mutable state on the owner thread (never
 * the `QUdpSocket` object from the caller thread).
 *
 * Session model: `bind()` is the server side - the first datagram
 * from an unknown endpoint opens a session (the packet's own session
 * id when non-zero, else the next free id from 1). `connectTo()` is
 * the client side: the peer endpoint is remembered and packets are
 * sent with the session id passed to `sendTo()` / `sendData()`
 * (0 lets the server allocate one on first contact).
 * `sendBroadcast()` sends session-0 datagrams to every known session.
 *
 * Sending an `AbstractData` goes through
 * `AbstractData::toPackage()` (the same conversion
 * `AbstractNode::sendData()` uses), so the payload is the serialized
 * data and the cmd is its `QH_PACKAGE` hash16; the raw-byte overloads
 * take the already-serialized payload and cmd explicitly.
 */
class HEARTSHARED_EXPORT StreamUdpSocket : public Async {
    Q_OBJECT
public:
    /// Retransmits per reliable message (initial send + these).
    static constexpr int kMaxRetransmits = 3;
    /// Retransmit interval in milliseconds.
    static constexpr int kRetransmitIntervalMs = 50;
    /// Maximum reliable-send-cache entries (LRU eviction).
    static constexpr int kReliableCacheSize = 256;
    /// Maximum partially reassembled message groups (bounded table).
    static constexpr int kMaxFragmentGroups = 64;
    /// A fragment group with no new fragment for this long is evicted.
    static constexpr int kFragmentTimeoutMs = 10000;
    /// Maximum total payload bytes one reassembly group may hold: a
    /// remote sender must not be able to grow a group without bound.
    static constexpr int kMaxReassemblyBytes = 4 * 1024 * 1024;

    explicit StreamUdpSocket(QThread *thread = nullptr);
    ~StreamUdpSocket() override;

    /// Server side: bind the socket and open sessions on first contact.
    bool bind(const HostAddress &endpoint);
    /// Client side: remember the peer endpoint for `sendTo()`.
    bool connectTo(const HostAddress &endpoint);

    /// Send one packet (cmd 0) on `ch` to `sessionId`.
    void sendTo(int sessionId, StreamChannel ch, const QByteArray &payload);
    /// Send one packet with an explicit `cmd` on `ch` to `sessionId`.
    void sendTo(int sessionId, StreamChannel ch, quint16 cmd, const QByteArray &payload);

    /// Broadcast one packet (session 0, cmd 0) to all known sessions.
    void sendBroadcast(StreamChannel ch, const QByteArray &payload);
    /// Broadcast one packet with an explicit `cmd` to all known sessions.
    void sendBroadcast(StreamChannel ch, quint16 cmd, const QByteArray &payload);

    /// Send `data` on `ch` to `sessionId` via `AbstractData::toPackage()`.
    /// A `MultiversionData` is sent at its latest supported version
    /// (`packageVersion()`): the UDP path has no version negotiation with
    /// the peer, and the receiver's `MultiversionData::fromStream()`
    /// auto-detects the magic-tagged payload.
    /// @return the package hash, or 0 when the data cannot be converted
    ///         or the socket is not running.
    unsigned int sendData(const PKG::AbstractData *data, int sessionId, StreamChannel ch);
    /// Broadcast `data` on `ch` via `AbstractData::toPackage()`.
    /// @return the package hash, or 0 on failure.
    unsigned int sendData(const PKG::AbstractData *data, StreamChannel ch);

    /// Close one session (emits `sessionClosed` with `Local`).
    void close(int sessionId);
    /// Close the socket and all sessions.
    void close();

    /// Relay mode (section 3.9.5, M9): outgoing packets then use version 2
    /// and `relaySessionId` in the session field. The relay proxying
    /// itself is M9; this only carries the mode state. The relay header
    /// is applied by the single `applyFraming()` helper, so sends,
    /// broadcasts, acks and their sequence/cache keys stay consistent.
    void setRelay(bool relayMode, quint32 relaySessionId);
    /// Reads the relay state on the owner thread (thread-safe getter).
    bool relayMode() const;
    /// Reads the relay state on the owner thread (thread-safe getter).
    quint32 relaySessionId() const;

    /// The bound local address (valid after `bind()`). Reads the socket
    /// on the owner thread, never from the caller thread.
    HostAddress localAddress() const;

    /// Statistics getters: the counters are updated on the IO thread and
    /// read here lock-free (atomics).
    quint64 droppedCount() const { return _dropped.load(); }
    quint64 retransmitCount() const { return _retransmits.load(); }
    quint64 ackCount() const { return _acks.load(); }
    int pendingReliableCount() const { return _pendingReliable.load(); }

signals:
    /// @brief packetReceived emitted for a complete (reassembled) packet.
    ///        On the server side @a sessionId is the session opened for
    ///        the sender endpoint, not necessarily the wire session id.
    void packetReceived(int sessionId, QH::StreamChannel ch, const QH::StreamPacket &pkt);
    void sessionOpened(int sessionId, const QH::HostAddress &from);
    void sessionClosed(int sessionId, QH::StreamCloseReason reason);

private:
    // Key of the reliable send cache: (destination, seq, session).
    // HostAddress::toString() includes the port, so the key is
    // unambiguous (QH::qHash(HostAddress) drops the port for
    // non-localhost addresses and cannot be used here).
    struct ReliableKey {
        HostAddress destination;
        quint32 seq = 0;
        quint32 session = 0;
        bool operator==(const ReliableKey &other) const {
            return destination == other.destination && seq == other.seq
                    && session == other.session;
        }
    };

    struct ReliableEntry {
        StreamPacket packet; //!< the whole (unfragmented) packet
        HostAddress destination;
        int retransmitsDone = 0;
        qint64 deadlineMs = 0;
    };

    // Key of a partially reassembled message: (sender, session, channel,
    // seq). The sender is part of the key: two endpoints may legitimately
    // use the same (session, channel, seq) for unrelated messages.
    struct FragmentKey {
        QString sender; //!< HostAddress::toString() of the sender
        quint32 session = 0;
        quint8 channel = 0;
        quint32 seq = 0;
        bool operator==(const FragmentKey &other) const {
            return sender == other.sender && session == other.session
                    && channel == other.channel && seq == other.seq;
        }
    };

    struct FragmentGroup {
        HostAddress sender;
        StreamPacket first; //!< template fragment, keeps (session, channel, seq, cmd)
        quint16 lastIndex = 0; //!< valid when haveLast
        bool haveLast = false;
        QHash<quint16, QByteArray> parts;
        quint64 totalBytes = 0; //!< bounded: at most kMaxReassemblyBytes
        qint64 lastUpdateMs = 0; //!< for the inactivity eviction
    };

    bool bindImpl(const HostAddress &endpoint);
    bool connectToImpl(const HostAddress &endpoint);
    /// @return true when every datagram of the (possibly fragmented)
    ///         packet was written; false when the socket is closed, the
    ///         session/peer is unknown or a write failed.
    bool sendToImpl(int sessionId, StreamChannel ch, quint16 cmd, const QByteArray &payload);
    /// @return true when every datagram was written to every known
    ///         session; false when the socket is closed/not bound as a
    ///         server, no session is known, or a write failed.
    bool sendBroadcastImpl(StreamChannel ch, quint16 cmd, const QByteArray &payload);
    void closeImpl(int sessionId);
    void closeImpl();
    void setRelayImpl(bool relayMode, quint32 relaySessionId);
    /// The single place the wire header is finalized: the version
    /// (1, or 2 in relay mode) and the wire session (the relay session
    /// in relay mode). Sends, broadcasts and acks all go through here,
    /// and their sequence/cache keys use the packet's final session.
    void applyFraming(StreamPacket &packet) const;

    void ensureSocket();
    void ensureRetransmitTimer();
    void onReadyRead();
    void onRetransmitTick();
    void cacheReliable(const ReliableKey &key, const ReliableEntry &entry);
    void uncacheReliable(const ReliableKey &key);
    bool sendDatagrams(const StreamPacket &packet, const HostAddress &destination);
    bool wireSessionAllowed(const StreamPacket &pkt, const HostAddress &from) const;
    void dispatchReceived(const StreamPacket &pkt, const HostAddress &from);
    void bufferFragment(const StreamPacket &pkt, const HostAddress &from);
    void sendAck(const HostAddress &to, quint32 ackedSeq, quint32 session);
    static quint64 sessionChannelKey(quint32 session, StreamChannel ch);
    static QString endpointKey(const HostAddress &address) { return address.toString(); }
    friend uint qHash(const ReliableKey &key);
    friend uint qHash(const FragmentKey &key);

    QUdpSocket *_socket = nullptr;
    QTimer *_retransmitTimer = nullptr;
    bool _serverMode = false;
    bool _closed = true;
    bool _relayMode = false;
    quint32 _relaySessionId = 0;
    HostAddress _peer; //!< client side: the remembered peer endpoint
    bool _hasPeer = false;
    QHash<QString, int> _endpointToSession; //!< key: HostAddress::toString()
    QMap<int, HostAddress> _sessionToEndpoint;
    int _nextSessionId = 1;
    QMap<quint64, quint32> _sendSeq; //!< key: sessionChannelKey(session, ch)
    // Last received seq, keyed by "endpoint/wireSession/channel": the
    // wire session is what the sender sequences by (a client may switch
    // wire ids, e.g. 1 then 0), and the endpoint distinguishes two
    // senders that both use wire session 0.
    QMap<QString, quint32> _lastReceivedSeq;
    QHash<ReliableKey, ReliableEntry> _reliableCache; //!< reliable send cache
    std::list<ReliableKey> _reliableOrder; //!< LRU insertion order of _reliableCache
    QHash<FragmentKey, FragmentGroup> _pendingFragments;
    // Statistics are written on the IO thread and read from any thread:
    // atomics keep the getters lock-free and race-free.
    std::atomic<quint64> _dropped{0};
    std::atomic<quint64> _retransmits{0};
    std::atomic<quint64> _acks{0};
    std::atomic<int> _pendingReliable{0}; //!< size of _reliableCache
};

} // namespace QH

Q_DECLARE_METATYPE(QH::StreamCloseReason)

#endif // STREAMUDPSOCKET_H
