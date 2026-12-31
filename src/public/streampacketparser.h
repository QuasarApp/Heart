/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#ifndef STREAMPACKETPARSER_H
#define STREAMPACKETPARSER_H

#include "streampacket.h"
#include "heart_global.h"
#include "iparser.h"

#include <QObject>
#include <QSharedPointer>

namespace QH {

/**
 * @brief The StreamPacketParser class maps a StreamPacket's `cmd` onto an
 *        `QH::PKG::AbstractData` class (issue #272, milestone M2).
 *
 * It is an `QH::iParser` like every other Heart parser (see README.md):
 * it inherits the `PacksMap` factory table and
 * `registerPackageType<T>()` / `genPackage()` / `checkCommand()` /
 * `registeredTypes()` / `multiVersionPackages()` from `iParser`
 * instead of duplicating them, and implements the `iParser` interface
 * (`parsePackage()`, `version()`, `parserId()`). The UDP path has no
 * `AbstractNode` and no TCP `AbstractNodeInfo` sender, so the parser
 * is constructed node-less (`iParser(nullptr)`); its `sendData()`
 * overrides return 0 rather than dereferencing a TCP node, and
 * `parsePackage()` validates the already-prepared data and emits
 * `dataReceived()` (the `AbstractNodeInfo *` sender is unused).
 *
 * `parse()` rebuilds the Heart `Package` (header command + size +
 * `calcHash()`) from the datagram, creates the data through the
 * inherited `genPackage()`, fills it via `AbstractData::fromPackage()`
 * and dispatches it through `parsePackage()`, exactly like
 * `AbstractNode::prepareData()` does for TCP packages, so a payload
 * is accepted only when the package header validates and the data
 * reports `isValid()`.
 */
class HEARTSHARED_EXPORT StreamPacketParser : public iParser {
    Q_OBJECT
public:
    /// @brief StreamPacketParser creates a node-less UDP parser.
    explicit StreamPacketParser(QObject *parent = nullptr);

    // iParser interface: validates prepared data (command matches the
    // header, data isValid()) and emits dataReceived(); the sender is
    // nullptr on the UDP path.
    ParserResult parsePackage(const QSharedPointer<PKG::AbstractData> &pkg,
                              const Header &pkgHeader,
                              AbstractNodeInfo *sender) override;
    int version() const override;
    QString parserId() const override;

    /**
     * @brief parse creates the registered AbstractData for `pkt.payloadCommand`
     *        and fills it from `pkt.payload` through the Heart
     *        `Package` (see the class doc), dispatching it through
     *        `parsePackage()`. On success `out` holds the new object;
     *        on an unknown `cmd` or a payload error `out` is reset to
     *        nullptr and `unknownCommandCount()` is incremented for
     *        unknown commands only. Returns true on success.
     */
    bool parse(const StreamPacket &pkt, QSharedPointer<PKG::AbstractData> &out);

    /// @brief unknownCommandCount number of dropped unknown-cmd packets.
    quint64 unknownCommandCount() const { return _unknownCommandCount; }

signals:
    /// @brief dataReceived emitted by parsePackage() for a valid package.
    void dataReceived(const QSharedPointer<PKG::AbstractData> &pkg,
                      const Header &pkgHeader);

protected:
    // No TCP node on the UDP path: sending through the base class
    // would dereference a null AbstractNode.
    unsigned int sendData(const PKG::AbstractData *resp, const HostAddress &address,
                          const Header *req = nullptr) const override;
    unsigned int sendData(const PKG::AbstractData *resp, const AbstractNodeInfo *node,
                          const Header *req = nullptr) const override;

private:
    quint64 _unknownCommandCount = 0;
};

} // namespace QH

#endif // STREAMPACKETPARSER_H
