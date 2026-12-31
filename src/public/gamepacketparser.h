/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#ifndef GAMEPACKETPARSER_H
#define GAMEPACKETPARSER_H

#include "gamepacket.h"
#include "heart_global.h"
#include "iparser.h"

#include <QObject>
#include <QSharedPointer>

namespace QH {

/**
 * @brief The GamePacketParser class maps a GamePacket's `cmd` onto an
 *        `QH::PKG::AbstractData` class (issue #272, milestone M2).
 *
 * Deliberately NOT an `QH::iParser` subclass: `iParser` is bound to an
 * `AbstractNode` (its constructor takes the node and `parsePackage`
 * receives a `QSharedPointer<AbstractData>` plus a `Header` and an
 * `AbstractNodeInfo *` sender). The section 3.4.1 UDP path has neither
 * a node nor a TCP connection - `GameUdpSocket` owns a
 * `GamePacketParser` directly and feeds it reassembled datagrams.
 *
 * What IS shared with the TCP path is the package registry, so this
 * class reuses `iParser`'s exact vocabulary instead of inventing a
 * parallel one: the same `PacksMap` factory table, the same
 * `registerPackageType<T>()` (including the `MultiversionData`
 * bookkeeping), `genPackage()` / `checkCommand()` /
 * `registeredTypes()` / `multiVersionPackages()`. `parse()` rebuilds
 * the Heart `Package` (header command + size + `calcHash()`) from the
 * datagram and goes through `AbstractData::fromPackage()`, exactly
 * like `AbstractNode::prepareData()` does for TCP packages, so a
 * payload is accepted only when the package header validates and the
 * data reports `isValid()`.
 */
class HEARTSHARED_EXPORT GamePacketParser : public QObject {
    Q_OBJECT
public:
    using Factory = typename PacksMap::mapped_type;

    explicit GamePacketParser(QObject *parent = nullptr);

    /**
     * @brief registerPackageType registers package class T under its
     *        `T::command()` (the QH_PACKAGE hash16), recording its
     *        version range when T is a MultiversionData - the same
     *        semantics as `iParser::registerPackageType<T>()`.
     */
    template<class T>
    void registerPackageType() {
        _registeredTypes[T::command()] = []() {
            return new T();
        };

        if constexpr(std::is_base_of_v<PKG::MultiversionData, T>) {
            T tmp;
            if (const DistVersion &distVersion = tmp.packageVersion()) {
                _multiVersionPackages[tmp.cmd()] = distVersion;
            }
        }
    }

    /// @brief registerCommand registers a factory for `cmd`.
    void registerCommand(quint16 cmd, Factory factory);

    /// @brief isRegistered true when `cmd` has a registered factory.
    bool isRegistered(quint16 cmd) const { return checkCommand(cmd); }

    /**
     * @brief genPackage creates an empty registered AbstractData for
     *        `cmd`, or nullptr when `cmd` is not registered - the same
     *        contract as `iParser::genPackage()`.
     */
    QSharedPointer<PKG::AbstractData> genPackage(unsigned short cmd) const;

    /// @brief checkCommand true when `cmd` has a registered factory.
    bool checkCommand(unsigned short cmd) const;

    /// @brief registeredTypes the command -> factory table.
    const PacksMap &registeredTypes() const;

    /// @brief multiVersionPackages version ranges of registered multiversion packages.
    const PackagesVersionData &multiVersionPackages() const;

    /**
     * @brief parse creates the registered AbstractData for `pkt.cmd`
     *        and fills it from `pkt.payload` through the Heart
     *        `Package` (see the class doc). On success `out` holds the
     *        new object; on an unknown `cmd` or a payload error `out`
     *        is reset to nullptr and `unknownCommandCount()` is
     *        incremented for unknown commands only. Returns true on
     *        success.
     */
    bool parse(const GamePacket &pkt, QSharedPointer<PKG::AbstractData> &out) const;

    /// @brief unknownCommandCount number of dropped unknown-cmd packets.
    quint64 unknownCommandCount() const { return _unknownCommandCount; }

private:
    PacksMap _registeredTypes;
    PackagesVersionData _multiVersionPackages;
    mutable quint64 _unknownCommandCount = 0;
};

} // namespace QH

#endif // GAMEPACKETPARSER_H
