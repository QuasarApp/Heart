/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#ifndef GAMEUDPSOCKET_H
#define GAMEUDPSOCKET_H

#include "gamepacket.h"
#include "heart_global.h"
#include "hostaddress.h"

#include <QHash>
#include <QMap>
#include <QMetaType>
#include <QObject>
#include <QThread>
#include <list>

class QUdpSocket;
class QTimer;

namespace QH {

/**
 * @brief The GameCloseReason enum — why a GameUdpSocket session closed.
 */
enum class GameCloseReason : quint8 {
    PeerClosed = 0, //!< the peer closed the session cleanly
    Timeout    = 1, //!< the keepalive/ack timeout expired
    Error      = 2, //!< a socket error
    Local      = 3  //!< closed locally by this endpoint
};

/**
 * @brief The GameUdpSocket class is the HEART UDP transport of
 *        docs/implementation-plans/04-05 (issue #272, milestone M2):
 *        `QH::GamePacket` framing over one `QUdpSocket`, per-(session,
 *        channel) sequencing, fragmentation/reassembly, and §3.4.3
 *        QoS — only the Meta channel is reliable (ack + ≤3 retransmits
 *        @50 ms, LRU-256 send cache); Snapshot/Input/Chat are
 *        fire-and-forget with in-order, latest-wins delivery.
 *
 * Threading: pass the IO thread to the constructor (the
 * `QH::Async` thread pattern). The socket lives on that thread; the
 * public API is safe to call from any thread (bool-returning methods
 * dispatch with a blocking queued call, sends with a queued call),
 * so the world tick never blocks on the network (R1). With no
 * thread, everything runs on the calling thread.
 *
 * Session model: `bind()` is the server side — the first datagram
 * from an unknown endpoint opens a session (the packet's own session
 * id when non-zero, else the next free id from 1). `connectTo()` is
 * the client side: the peer endpoint is remembered and packets are
 * sent with the local session id (`setLocalSessionId`, default 1).
 * `sendBroadcast()` sends session-0 datagrams to every known session.
 */
class HEARTSHARED_EXPORT GameUdpSocket : public QObject {
    Q_OBJECT
public:
    /// Retransmits per reliable message (initial send + these).
    static constexpr int kMaxRetransmits = 3;
    /// Retransmit interval in milliseconds.
    static constexpr int kRetransmitIntervalMs = 50;
    /// Maximum reliable-send-cache entries (LRU eviction).
    static constexpr int kReliableCacheSize = 256;

    explicit GameUdpSocket(QThread *thread = nullptr);
    ~GameUdpSocket() override;

    /// Server side: bind the socket and open sessions on first contact.
    bool bind(const HostAddress &endpoint);
    /// Client side: remember the peer endpoint for `sendTo()`.
    bool connectTo(const HostAddress &endpoint);

    /// Send one packet (cmd 0) on `ch` to `sessionId`.
    void sendTo(int sessionId, GameChannel ch, const QByteArray &payload);
    /// Send one packet with an explicit `cmd` on `ch` to `sessionId`.
    void sendTo(int sessionId, GameChannel ch, quint16 cmd, const QByteArray &payload);

    /// Broadcast one packet (session 0, cmd 0) to all known sessions.
    void sendBroadcast(GameChannel ch, const QByteArray &payload);
    /// Broadcast one packet with an explicit `cmd` to all known sessions.
    void sendBroadcast(GameChannel ch, quint16 cmd, const QByteArray &payload);

    /// Close one session (emits `sessionClosed` with `Local`).
    void close(int sessionId);
    /// Close the socket and all sessions.
    void close();

    /// Relay mode (§3.9.5, M9): outgoing packets then use version 2
    /// and `relaySessionId` in the session field. The relay proxying
    /// itself is M9; this only carries the mode state.
    void setRelay(bool relayMode, quint32 relaySessionId);
    bool relayMode() const { return _relayMode; }
    quint32 relaySessionId() const { return _relaySessionId; }

    /// The session id a client sends with (default 1).
    void setLocalSessionId(int sessionId);
    int localSessionId() const { return _localSessionId; }

    /// The bound local address (valid after `bind()`).
    HostAddress localAddress() const;

    quint64 droppedCount() const { return _dropped; }
    quint64 retransmitCount() const { return _retransmits; }
    quint64 ackCount() const { return _acks; }
    int pendingReliableCount() const { return static_cast<int>(_reliableCache.size()); }

signals:
    void packetReceived(int sessionId, QH::GameChannel ch, const QH::GamePacket &pkt);
    void sessionOpened(int sessionId, const QH::HostAddress &from);
    void sessionClosed(int sessionId, QH::GameCloseReason reason);

private:
    struct ReliableEntry {
        GamePacket packet; //!< the whole (unfragmented) packet
        HostAddress destination;
        int retransmitsDone = 0;
        qint64 deadlineMs = 0;
    };

    struct FragmentGroup {
        HostAddress sender;
        quint16 lastIndex = 0; //!< valid when haveLast
        bool haveLast = false;
        QHash<quint16, QByteArray> parts;
    };

    void bindImpl(const HostAddress &endpoint);
    void connectToImpl(const HostAddress &endpoint);
    void sendToImpl(int sessionId, GameChannel ch, quint16 cmd, const QByteArray &payload);
    void sendBroadcastImpl(GameChannel ch, quint16 cmd, const QByteArray &payload);
    void closeImpl(int sessionId);
    void closeImpl();
    void setRelayImpl(bool relayMode, quint32 relaySessionId);
    void setLocalSessionIdImpl(int sessionId);

    void onReadyRead();
    void onRetransmitTick();
    void cacheReliable(const quint64 key, const ReliableEntry &entry);
    void uncacheReliable(const quint64 key);
    bool sendDatagrams(const GamePacket &packet, const HostAddress &destination);
    void dispatchReceived(const GamePacket &pkt, const HostAddress &from);
    void bufferFragment(const GamePacket &pkt, const HostAddress &from);
    void sendAck(const HostAddress &to, quint32 ackedSeq, quint32 session);
    static quint64 pendingKey(const HostAddress &destination, quint32 seq, quint32 session);
    static quint64 sessionChannelKey(quint32 session, GameChannel ch);

    QUdpSocket *_socket = nullptr;
    QTimer *_retransmitTimer = nullptr;
    bool _serverMode = false;
    bool _closed = true;
    bool _relayMode = false;
    quint32 _relaySessionId = 0;
    int _localSessionId = 1;
    HostAddress _peer; //!< client side: the remembered peer endpoint
    bool _hasPeer = false;
    QMap<quint64, int> _endpointToSession;
    QMap<int, HostAddress> _sessionToEndpoint;
    int _nextSessionId = 1;
    QMap<quint64, quint32> _sendSeq; //!< key: sessionChannelKey(session, ch)
    QMap<quint64, quint32> _lastReceivedSeq;
    QMap<quint64, ReliableEntry> _reliableCache; //!< reliable send cache
    std::list<quint64> _reliableOrder; //!< LRU insertion order of _reliableCache
    QMap<quint64, FragmentGroup> _pendingFragments; //!< key: (session, channel, seq)
    quint64 _dropped = 0;
    quint64 _retransmits = 0;
    quint64 _acks = 0;
};

} // namespace QH

Q_DECLARE_METATYPE(QH::GameCloseReason)

#endif // GAMEUDPSOCKET_H

