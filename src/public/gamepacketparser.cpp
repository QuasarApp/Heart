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
        _factories.insert(cmd, std::move(factory));
    }
}

bool GamePacketParser::isRegistered(quint16 cmd) const {
    return _factories.contains(cmd);
}

bool GamePacketParser::parse(const GamePacket &pkt, PKG::AbstractData *&out) const {
    out = nullptr;
    const auto it = _factories.constFind(pkt.cmd);
    if (it == _factories.constEnd()) {
        ++_unknownCommandCount;
        return false;
    }
    PKG::AbstractData *data = it.value()();
    if (!data) {
        return false;
    }
    Package package;
    package.data = pkt.payload;
    data->fromPackage(package);
    if (!data->isValid()) {
        delete data;
        return false;
    }
    out = data;
    return true;
}

bool GamePacketParser::parse(const GamePacket &pkt,
                             QSharedPointer<PKG::AbstractData> &out) const {
    out.reset();
    PKG::AbstractData *raw = nullptr;
    if (!parse(pkt, raw)) {
        return false;
    }
    out.reset(raw);
    return true;
}

} // namespace QH
