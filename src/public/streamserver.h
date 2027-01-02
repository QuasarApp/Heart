/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#ifndef STREAMSERVER_H
#define STREAMSERVER_H

#include "streamnode.h"

namespace QH {

/// A server node using the UDP stream transport.
class HEARTSHARED_EXPORT StreamServer : public StreamNode {
    Q_OBJECT
public:
    explicit StreamServer(QThread *ioThread = nullptr, QObject *parent = nullptr);

    NodeType nodeType() const override;
};

} // namespace QH

#endif // STREAMSERVER_H
