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

#include <QHash>
#include <QObject>
#include <QSharedPointer>
#include <functional>

namespace QH {
namespace PKG {
class AbstractData;
} // namespace PKG
} // namespace QH

namespace QH {

/**
 * @brief The GamePacketParser class maps a GamePacket's `cmd` onto an
 *        `QH::PKG::AbstractData` class (issue #272, milestone M2).
 *
 * Deliberately NOT an `QH::iParser` subclass: `iParser` is bound to an
 * `AbstractNode` (its constructor takes the node and `parsePackage`
 * receives a `QSharedPointer<AbstractData>` plus a `Header`). The
 * §3.4.1 UDP path has neither — `GameUdpTransport` owns a
 * `GamePacketParser` directly and feeds it raw datagrams.
 *
 * The table is factory-based, mirroring `iParser::PacksMap`: an
 * `AbstractData` prototype instance cannot be cloned (the class has
 * no clone/copy factory), so registration takes a factory (or the
 * `registerPackageType<T>()` template, which uses `T::command()`).
 */
class HEARTSHARED_EXPORT GamePacketParser : public QObject {
    Q_OBJECT
public:
    using Factory = std::function<PKG::AbstractData *()>;

    explicit GamePacketParser(QObject *parent = nullptr);

    /**
     * @brief registerPackageType registers package class T under its
     *        `T::command()` (the QH_PACKAGE hash16).
     */
    template<class T>
    void registerPackageType() {
        registerCommand(static_cast<quint16>(T::command()),
                        []() -> PKG::AbstractData * { return new T(); });
    }

    /// @brief registerCommand registers a factory for `cmd`.
    void registerCommand(quint16 cmd, Factory factory);

    /// @brief isRegistered true when `cmd` has a registered factory.
    bool isRegistered(quint16 cmd) const;

    /**
     * @brief parse creates the registered AbstractData for `pkt.cmd()`
     *        and fills it from `pkt.payload` via `fromPackage`.
     *        On success `out` owns the new object (caller deletes it);
     *        on an unknown `cmd` or a payload error `out` is nullptr
     *        and `unknownCommandCount()` is incremented for unknown
     *        commands. Returns true on success.
     */
    bool parse(const GamePacket &pkt, PKG::AbstractData *&out) const;

    /// @brief parse shared-pointer variant of the raw-pointer parse().
    bool parse(const GamePacket &pkt, QSharedPointer<PKG::AbstractData> &out) const;

    /// @brief unknownCommandCount number of dropped unknown-cmd packets.
    quint64 unknownCommandCount() const { return _unknownCommandCount; }

private:
    QHash<quint16, Factory> _factories;
    mutable quint64 _unknownCommandCount = 0;
};

} // namespace QH

#endif // GAMEPACKETPARSER_H
