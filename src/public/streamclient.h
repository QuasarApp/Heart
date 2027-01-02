/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#ifndef STREAMCLIENT_H
#define STREAMCLIENT_H

#include "streamnode.h"

namespace QH {

/// A client node using the UDP stream transport.
class HEARTSHARED_EXPORT StreamClient : public StreamNode {
    Q_OBJECT
public:
    explicit StreamClient(QThread *ioThread = nullptr, QObject *parent = nullptr);

    NodeType nodeType() const override;
    bool run(const QString &address, unsigned short port) override;
    /// Node-style connection entry point; equivalent to connectTo().
    bool addNode(const HostAddress &address);
};

} // namespace QH

#endif // STREAMCLIENT_H
