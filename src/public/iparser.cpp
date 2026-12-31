/*
 * Copyright (C) 2022-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
*/


#include "iparser.h"

#include <abstractdata.h>
#include <qaglobalutils.h>
#include "abstractnode.h"

namespace QH {

iParser::iParser(AbstractNode *parentNode) {
    // A nullptr parent node is allowed for node-less parsers (e.g. the UDP
    // StreamPacketParser): such a parser only resolves commands and validates
    // packages, it never sends through a TCP node (its sendData overrides
    // return 0). TCP parsers must pass their AbstractNode.
    _node = parentNode;
}

QString iParser::pareseResultToString(const ParserResult &parseResult) {
    switch (parseResult)
    {
    case ParserResult::Processed:
        return "Processed";
    case ParserResult::NotProcessed:
        return "NotProcessed";

    default: return "Error";
    }
}

const PacksMap &iParser::registeredTypes() const {
    return _registeredTypes;
}

QSharedPointer<PKG::AbstractData> iParser::genPackage(unsigned short cmd) const {
    return QSharedPointer<PKG::AbstractData>(_registeredTypes.value(cmd, [](){return nullptr;})());
}

bool iParser::checkCommand(unsigned short cmd) const {
    return _registeredTypes.contains(cmd);
}

AbstractNode *iParser::node() const {
    return _node;
}

unsigned int iParser::sendData(const PKG::AbstractData *resp,
                               const HostAddress &address,
                               const Header *req) const{
    return node()->sendData(resp, address, req);
}

unsigned int iParser::sendData(const PKG::AbstractData *resp,
                               const AbstractNodeInfo *dist,
                               const Header *req) const {
    return node()->sendData(resp, dist, req);
}

const PackagesVersionData &iParser::multiVersionPackages() const {
    return _multiVersionPackages;
}

void iParser::initSupportedCommands() {}

QString iParser::toString() const {
    QString message = parserId() + " supports next commands:\n";

    for (auto it = _registeredTypes.keyBegin(); it != _registeredTypes.keyEnd(); ++it) {
        message += genPackage(*it)->cmdString() + " - " + QString::number(*it) + "\n";
    }

    return message;
}

}
