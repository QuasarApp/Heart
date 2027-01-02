/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#ifndef STREAMNODE_H
#define STREAMNODE_H

#include "abstractnode.h"
#include "streampacketparser.h"
#include "streamudpsocket.h"

#include <QHash>
#include <QSharedPointer>

namespace QH {

/**
 * @brief Common AbstractNode adapter for the UDP stream transport.
 *
 * StreamNode keeps the Heart node/parser lifecycle and package pipeline,
 * while StreamUdpSocket supplies the datagram transport. It is abstract:
 * use StreamClient or StreamServer for the concrete node type.
 */
class HEARTSHARED_EXPORT StreamNode : public AbstractNode {
    Q_OBJECT
public:
    explicit StreamNode(QThread *ioThread = nullptr, QObject *parent = nullptr);
    ~StreamNode() override;

    /// Bind a UDP server endpoint. StreamClient overrides this for connect.
    bool run(const QString &address, unsigned short port) override;
    /// Connect a UDP client to a server endpoint.
    bool connectTo(const HostAddress &endpoint);
    void stop() override;

    unsigned int sendData(const PKG::AbstractData *resp, const HostAddress &address,
                          const Header *req = nullptr) override;
    unsigned int sendData(const PKG::AbstractData *resp, const AbstractNodeInfo *node,
                          const Header *req = nullptr) override;
    /// Send a package to a specific UDP session/channel.
    unsigned int sendData(const PKG::AbstractData *resp, int sessionId,
                          StreamChannel ch = StreamChannel::Meta);
    /// Broadcast a package to all known UDP sessions.
    unsigned int sendBroadcast(const PKG::AbstractData *resp,
                               StreamChannel ch = StreamChannel::Meta);

    StreamUdpSocket *udpSocket();
    QSharedPointer<StreamPacketParser> streamParser() const;

signals:
    void dataReceived(const QSharedPointer<PKG::AbstractData> &pkg,
                      const Header &pkgHeader, int sessionId);
    void sessionOpened(int sessionId, const QH::HostAddress &from);
    void sessionClosed(int sessionId, QH::StreamCloseReason reason);

private:
    void handleSessionOpened(int sessionId, const HostAddress &from);
    void handleSessionClosed(int sessionId, StreamCloseReason reason);
    void handlePacketReceived(int sessionId, StreamChannel ch, const StreamPacket &pkt);
    int sessionForAddress(const HostAddress &address) const;
    AbstractNodeInfo *senderFor(const HostAddress &address);
    bool packageForData(const PKG::AbstractData *resp, AbstractNodeInfo *sender,
                        const Header *req, Package &package) const;

    StreamUdpSocket _udp;
    QSharedPointer<StreamPacketParser> _streamParser;
    QHash<QString, int> _endpointSessions;
    QHash<int, HostAddress> _sessionEndpoints;
    QHash<QString, QSharedPointer<AbstractNodeInfo>> _senders;
    HostAddress _peerEndpoint;
    bool _hasPeer = false;
    int _peerSession = 0;
    bool _serverMode = false;
};

} // namespace QH

#endif // STREAMNODE_H
