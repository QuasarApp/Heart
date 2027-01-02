/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#include "streampacketparser.h"

#include <abstractdata.h>
#include <package.h>

namespace QH {

StreamPacketParser::StreamPacketParser(AbstractNode *parentNode) : iParser(parentNode) {
}

ParserResult StreamPacketParser::parsePackage(const QSharedPointer<PKG::AbstractData> &pkg,
                                           const Header &pkgHeader,
                                           AbstractNodeInfo * /*sender*/) {
    // Validate the prepared package and emit it to the node/parser
    // consumer. StreamNode supplies the UDP sender; direct parse() calls
    // use nullptr because they have no endpoint context.
    if (!pkg || !pkg->isValid() || pkg->cmd() != pkgHeader.command) {
        return ParserResult::Error;
    }
    emit dataReceived(pkg, pkgHeader);
    return ParserResult::Processed;
}

int StreamPacketParser::version() const {
    return StreamPacket::Version;
}

QString StreamPacketParser::parserId() const {
    return QStringLiteral("StreamPacketParser");
}

quint64 StreamPacketParser::unknownCommandCount() const {
    return _unknownCommandCount;
}

bool StreamPacketParser::parse(const StreamPacket &pkt, QSharedPointer<PKG::AbstractData> &out) {
    out.reset();

    // Rebuild the Heart Package the TCP path would have received: the
    // datagram carries only the payload, the header (command, size and
    // calcHash) is recomputed and validated by Package::isValid().
    Package package;
    package.data = pkt.payload;
    package.hdr.command = pkt.payloadCommand;
    package.hdr.size = static_cast<unsigned int>(pkt.payload.size());
    package.hdr.hash = package.calcHash();
    if (!package.isValid()) {
        return false;
    }

    auto data = genPackage(pkt.payloadCommand);
    if (!data) {
        ++_unknownCommandCount;
        return false;
    }

    data->fromPackage(package);
    if (parsePackage(data, package.hdr, nullptr) != ParserResult::Processed) {
        return false;
    }

    out = data;
    return true;
}

} // namespace QH
