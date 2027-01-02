/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#include "streamnode.h"

#include <multiversiondata.h>

#include <QHostAddress>

namespace QH {

StreamNode::StreamNode(QThread *ioThread, QObject *parent)
    : AbstractNode(parent), _udp(ioThread) {
    _streamParser = addApiParserNative<StreamPacketParser>();

    connect(&_udp, &StreamUdpSocket::sessionOpened, this,
            [this](int sessionId, const HostAddress &from) {
                handleSessionOpened(sessionId, from);
            }, Qt::QueuedConnection);
    connect(&_udp, &StreamUdpSocket::sessionClosed, this,
            [this](int sessionId, StreamCloseReason reason) {
                handleSessionClosed(sessionId, reason);
            }, Qt::QueuedConnection);
    connect(&_udp, &StreamUdpSocket::packetReceived, this,
            [this](int sessionId, StreamChannel ch, const StreamPacket &pkt) {
                handlePacketReceived(sessionId, ch, pkt);
            }, Qt::QueuedConnection);
}

StreamNode::~StreamNode() {
    stop();
}

bool StreamNode::run(const QString &address, unsigned short port) {
    if (!port) {
        return false;
    }
    HostAddress endpoint(address, port);
    if (address.isEmpty()) {
        endpoint = HostAddress{QHostAddress::Any, port};
    }
    if (!_udp.bind(endpoint)) {
        return false;
    }
    _serverMode = true;
    _hasPeer = false;
    return true;
}

bool StreamNode::connectTo(const HostAddress &endpoint) {
    if (!endpoint.isValid()) {
        return false;
    }
    if (!_udp.connectTo(endpoint)) {
        return false;
    }
    _serverMode = false;
    _hasPeer = true;
    _peerEndpoint = endpoint;
    _peerSession = 0;
    _sessionEndpoints.insert(0, endpoint);
    return true;
}

void StreamNode::stop() {
    _udp.close();
    _endpointSessions.clear();
    _sessionEndpoints.clear();
    _senders.clear();
    _hasPeer = false;
    _serverMode = false;
    AbstractNode::stop();
}

unsigned int StreamNode::sendData(const PKG::AbstractData *resp,
                                 const HostAddress &address, const Header *req) {
    if (!resp) {
        return 0;
    }
    const int sessionId = sessionForAddress(address);
    if (sessionId < 0) {
        return 0;
    }
    AbstractNodeInfo *sender = senderFor(address);
    if (!sender) {
        return 0;
    }
    Package package;
    if (!packageForData(resp, sender, req, package)) {
        return 0;
    }
    return _udp.sendPackage(package, sessionId, StreamChannel::Meta);
}

unsigned int StreamNode::sendData(const PKG::AbstractData *resp,
                                 const AbstractNodeInfo *node, const Header *req) {
    if (!node) {
        return 0;
    }
    return sendData(resp, node->networkAddress(), req);
}

unsigned int StreamNode::sendData(const PKG::AbstractData *resp, int sessionId,
                                 StreamChannel ch) {
    if (!resp || sessionId < 0) {
        return 0;
    }
    Package package;
    if (!packageForData(resp, nullptr, nullptr, package)) {
        return 0;
    }
    return _udp.sendPackage(package, sessionId, ch);
}

unsigned int StreamNode::sendBroadcast(const PKG::AbstractData *resp, StreamChannel ch) {
    if (!resp) {
        return 0;
    }
    Package package;
    if (!packageForData(resp, nullptr, nullptr, package)) {
        return 0;
    }
    return _udp.sendPackage(package, ch);
}

StreamUdpSocket *StreamNode::udpSocket() {
    return &_udp;
}

QSharedPointer<StreamPacketParser> StreamNode::streamParser() const {
    return _streamParser;
}

int StreamNode::sessionForAddress(const HostAddress &address) const {
    if (_hasPeer && address == _peerEndpoint) {
        return _peerSession;
    }
    const auto it = _endpointSessions.constFind(address.toString());
    return it == _endpointSessions.constEnd() ? -1 : it.value();
}

AbstractNodeInfo *StreamNode::senderFor(const HostAddress &address) {
    const QString key = address.toString();
    const auto existing = _senders.constFind(key);
    if (existing != _senders.constEnd()) {
        return existing.value().data();
    }

    QSharedPointer<AbstractNodeInfo> info(new AbstractNodeInfo(nullptr, &address));
    DistVersion version;
    version.setMin(static_cast<unsigned short>(_streamParser->version()));
    version.setMax(static_cast<unsigned short>(_streamParser->version()));
    VersionData versions;
    versions.insert(_streamParser->parserId(), version);
    info->setVersion(versions);
    info->setMultiVersionPackages(_streamParser->multiVersionPackages());
    info->setStatus(NodeCoonectionStatus::Connected);
    _senders.insert(key, info);
    return info.data();
}

bool StreamNode::packageForData(const PKG::AbstractData *resp,
                                AbstractNodeInfo *sender, const Header *req,
                                Package &package) const {
    if (!resp) {
        return false;
    }

    DistVersion version;
    if (sender) {
        version = sender->multiVersionPackages().value(resp->cmd());
    } else if (const auto *multi = dynamic_cast<const PKG::MultiversionData *>(resp)) {
        // UDP has no TCP version negotiation; MultiversionData carries its
        // own version tag and can be sent at its latest supported version.
        version = multi->packageVersion();
    }

    if (req && req->isValid()) {
        return resp->toPackage(package, version, req->hash);
    }
    return resp->toPackage(package, version);
}

void StreamNode::handleSessionOpened(int sessionId, const HostAddress &from) {
    _endpointSessions.insert(from.toString(), sessionId);
    _sessionEndpoints.insert(sessionId, from);
    emit sessionOpened(sessionId, from);
}

void StreamNode::handleSessionClosed(int sessionId, StreamCloseReason reason) {
    const HostAddress from = _sessionEndpoints.value(sessionId);
    if (from.isValid()) {
        _endpointSessions.remove(from.toString());
        _senders.remove(from.toString());
    }
    _sessionEndpoints.remove(sessionId);
    emit sessionClosed(sessionId, reason);
}

void StreamNode::handlePacketReceived(int sessionId, StreamChannel ch,
                                      const StreamPacket &pkt) {
    Q_UNUSED(ch)

    HostAddress from = _sessionEndpoints.value(sessionId);
    if (!from.isValid() && _hasPeer) {
        from = _peerEndpoint;
    }
    if (!from.isValid()) {
        return;
    }
    _sessionEndpoints.insert(sessionId, from);
    if (_hasPeer && sessionId > 0) {
        _peerSession = sessionId;
    }

    Package package;
    package.data = pkt.payload;
    package.hdr.command = pkt.payloadCommand;
    package.hdr.size = static_cast<unsigned int>(pkt.payload.size());
    package.hdr.hash = package.calcHash();
    if (!package.isValid()) {
        return;
    }

    AbstractNodeInfo *sender = senderFor(from);
    if (!sender) {
        return;
    }
    const auto data = prepareData(package, sender);
    if (!data) {
        return;
    }
    if (parsePackage(data, package.hdr, sender) == ParserResult::Processed) {
        emit dataReceived(data, package.hdr, sessionId);
    }
}

} // namespace QH
