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

class AbstractNode;

/**
 * @brief The StreamPacketParser class maps a StreamPacket's `cmd` onto an
 *        `QH::PKG::AbstractData` class (issue #272, milestone M2).
 *
 * It is an `QH::iParser` like every other Heart parser (see README.md):
 * it inherits the `PacksMap` factory table and
 * `registerPackageType<T>()` / `genPackage()` / `checkCommand()` /
 * `registeredTypes()` / `multiVersionPackages()` from `iParser`
 * instead of duplicating them, and implements the `iParser` interface
 * (`parsePackage()`, `version()`, `parserId()`). Like TCP parsers, it is
 * constructed with its owning `AbstractNode`; `AbstractNode::addApiParser()`
 * can therefore register it through the normal node parser pipeline.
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
    /// @brief StreamPacketParser creates a parser owned by @a parentNode.
    explicit StreamPacketParser(AbstractNode *parentNode);

    // iParser interface: validates prepared data (command matches the
    // header, data isValid()) and emits dataReceived(). StreamNode passes
    // its UDP AbstractNodeInfo sender; direct parse() calls may use nullptr.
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
    quint64 unknownCommandCount() const;

signals:
    /// @brief dataReceived emitted by parsePackage() for a valid package.
    void dataReceived(const QSharedPointer<PKG::AbstractData> &pkg,
                      const Header &pkgHeader);

private:
    quint64 _unknownCommandCount = 0;
};

} // namespace QH

#endif // STREAMPACKETPARSER_H
