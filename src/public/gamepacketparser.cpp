/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#include "gamepacketparser.h"

#include <abstractdata.h>
#include <package.h>

namespace QH {

GamePacketParser::GamePacketParser(QObject *parent) : QObject(parent) {
}

void GamePacketParser::registerCommand(quint16 cmd, Factory factory) {
    if (factory) {
        _registeredTypes.insert(cmd, std::move(factory));
    }
}

QSharedPointer<PKG::AbstractData> GamePacketParser::genPackage(unsigned short cmd) const {
    return QSharedPointer<PKG::AbstractData>(_registeredTypes.value(cmd, []() { return nullptr; })());
}

bool GamePacketParser::checkCommand(unsigned short cmd) const {
    return _registeredTypes.contains(cmd);
}

const PacksMap &GamePacketParser::registeredTypes() const {
    return _registeredTypes;
}

const PackagesVersionData &GamePacketParser::multiVersionPackages() const {
    return _multiVersionPackages;
}

bool GamePacketParser::parse(const GamePacket &pkt, QSharedPointer<PKG::AbstractData> &out) const {
    out.reset();

    // Rebuild the Heart Package the TCP path would have received: the
    // datagram carries only the payload, the header (command, size and
    // calcHash) is recomputed and validated by Package::isValid().
    Package package;
    package.data = pkt.payload;
    package.hdr.command = pkt.cmd;
    package.hdr.size = static_cast<unsigned int>(pkt.payload.size());
    package.hdr.hash = package.calcHash();
    if (!package.isValid()) {
        return false;
    }

    auto data = genPackage(pkt.cmd);
    if (!data) {
        ++_unknownCommandCount;
        return false;
    }

    data->fromPackage(package);
    if (!data->isValid()) {
        return false;
    }

    out = data;
    return true;
}

} // namespace QH
