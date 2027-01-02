/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#include "streamserver.h"

namespace QH {

StreamServer::StreamServer(QThread *ioThread, QObject *parent)
    : StreamNode(ioThread, parent) {
}

StreamNode::NodeType StreamServer::nodeType() const {
    return NodeType::Server;
}

} // namespace QH
