/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#include "streamclient.h"

namespace QH {

StreamClient::StreamClient(QThread *ioThread, QObject *parent)
    : StreamNode(ioThread, parent) {
}

StreamNode::NodeType StreamClient::nodeType() const {
    return NodeType::Client;
}

bool StreamClient::run(const QString &address, unsigned short port) {
    return connectTo(HostAddress(address, port));
}

bool StreamClient::addNode(const HostAddress &address) {
    return connectTo(address);
}

} // namespace QH
