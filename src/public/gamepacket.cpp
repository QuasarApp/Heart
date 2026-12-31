/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#include "gamepacket.h"

#include <crc/crchash.h>

#include <QtEndian>

namespace QH {
namespace {

void putU16(QByteArray &data, int offset, quint16 value) {
    qToBigEndian<quint16>(value, reinterpret_cast<quint8 *>(data.data() + offset));
}

void putU32(QByteArray &data, int offset, quint32 value) {
    qToBigEndian<quint32>(value, reinterpret_cast<quint8 *>(data.data() + offset));
}

quint16 getU16(const QByteArray &data, int offset) {
    return qFromBigEndian<quint16>(reinterpret_cast<const quint8 *>(data.constData() + offset));
}

quint32 getU32(const QByteArray &data, int offset) {
    return qFromBigEndian<quint32>(reinterpret_cast<const quint8 *>(data.constData() + offset));
}

/// CRC over bytes [2, headerSize()+payloadSize) with the CRC field zeroed
/// (the frag tail is excluded — see the GamePacket class doc).
quint16 calcCrc(const QByteArray &datagram) {
    QByteArray check = datagram;
    check[14] = '\0';
    check[15] = '\0';
    // Hash bytes [2, headerSize()+payloadSize): the whole datagram
    // minus the magic (2) and the frag tail.
    const int length = datagram.size() - 2 - static_cast<int>(GamePacket::fragFieldSize());
    return static_cast<quint16>(qa_common::hash16(check.constData() + 2, length));
}

} // namespace

// Out-of-line definitions of the static constexpr members: on Windows the
// HEARTSHARED_EXPORT (Q_DECL_IMPORT) class suppresses the C++17 implicit
// inline definition, so an odr-use (e.g. QCOMPARE on Magic) in a consumer
// TU needs a real definition exported from libHeart (undefined reference
// to __imp__ZN2QH10GamePacket5MagicE on MinGW otherwise).
constexpr quint16 GamePacket::Magic;
constexpr quint8 GamePacket::Version;
constexpr quint8 GamePacket::RelayVersion;
constexpr quint8 GamePacket::MaxVersion;
constexpr quint16 GamePacket::AckCmd;

bool GamePacket::toBytes(QByteArray &out) const {
    out = QByteArray(static_cast<int>(fixedSize()) + payload.size(), '\0');
    putU16(out, 0, magic);
    out[2] = static_cast<char>(version);
    out[3] = static_cast<char>(channel);
    putU32(out, 4, session);
    putU32(out, 8, seq);
    putU16(out, 12, cmd);
    out.replace(static_cast<int>(headerSize()), payload.size(), payload);
    // The CRC field is still zero here, so calcCrc() hashes exactly the
    // bytes the receiver hashes after zeroing the field back.
    putU16(out, 14, calcCrc(out));
    const quint16 frag = _isFragment
            ? static_cast<quint16>(((static_cast<unsigned int>(_fragmentIndex) + 1) << 1)
                                   | (_isLastFragment ? 1u : 0u))
            : quint16(0);
    putU16(out, static_cast<int>(headerSize()) + payload.size(), frag);
    return true;
}

bool GamePacket::fromBytes(const QByteArray &in) {
    if (in.size() < static_cast<int>(fixedSize())) {
        return false;
    }
    if (getU16(in, 0) != Magic) {
        return false;
    }
    const quint8 version = static_cast<quint8>(in[2]);
    if (version == 0 || version > MaxVersion) {
        return false;
    }
    if (getU16(in, 14) != calcCrc(in)) {
        return false;
    }
    const quint16 frag = getU16(in, in.size() - static_cast<int>(fragFieldSize()));
    quint16 index = 0;
    bool isFragment = false;
    bool isLast = false;
    if (frag != 0) {
        isFragment = true;
        isLast = (frag & 1) != 0;
        index = static_cast<quint16>((frag >> 1) - 1);
    }
    GamePacket parsed;
    parsed.magic = getU16(in, 0);
    parsed.version = version;
    parsed.channel = static_cast<quint8>(in[3]);
    parsed.session = getU32(in, 4);
    parsed.seq = getU32(in, 8);
    parsed.cmd = getU16(in, 12);
    parsed.crc = getU16(in, 14);
    parsed.payload = in.mid(static_cast<int>(headerSize()),
                            in.size() - static_cast<int>(fixedSize()));
    parsed._fragmentIndex = index;
    parsed._isFragment = isFragment;
    parsed._isLastFragment = isLast;
    *this = parsed;
    return true;
}

QVector<GamePacket> GamePacket::split(const GamePacket &whole) {
    QVector<GamePacket> result;
    if (whole.payload.size() <= static_cast<int>(maxPayload())) {
        GamePacket single = whole;
        single._fragmentIndex = 0;
        single._isFragment = false;
        single._isLastFragment = false;
        result.append(single);
        return result;
    }
    const int count = (whole.payload.size() + static_cast<int>(maxPayload()) - 1)
            / static_cast<int>(maxPayload());
    result.reserve(count);
    for (int index = 0; index < count; ++index) {
        GamePacket fragment = whole;
        const int offset = index * static_cast<int>(maxPayload());
        fragment.payload = whole.payload.mid(offset, static_cast<int>(maxPayload()));
        fragment._fragmentIndex = static_cast<quint16>(index);
        fragment._isFragment = true;
        fragment._isLastFragment = (index == count - 1);
        result.append(fragment);
    }
    return result;
}

bool GamePacket::reassemble(const QVector<GamePacket> &fragments, GamePacket &out) {
    if (fragments.isEmpty()) {
        return false;
    }
    if (fragments.size() == 1 && !fragments.first().isFragment()) {
        out = fragments.first();
        out._fragmentIndex = 0;
        out._isFragment = false;
        out._isLastFragment = false;
        return true;
    }
    const GamePacket &first = fragments.first();
    if (!first.isFragment()) {
        return false;
    }
    // The count is defined by the fragment flagged last.
    quint16 count = 0;
    for (const GamePacket &fragment : fragments) {
        if (fragment.isLastFragment()) {
            count = static_cast<quint16>(fragment.fragmentIndex() + 1);
        }
    }
    if (count == 0 || static_cast<int>(count) != fragments.size()) {
        return false;
    }
    QVector<QByteArray> parts(count);
    QVector<bool> seen(count, false);
    for (const GamePacket &fragment : fragments) {
        if (!fragment.isFragment()
                || fragment.session != first.session || fragment.channel != first.channel
                || fragment.version != first.version || fragment.cmd != first.cmd
                || fragment.seq != first.seq
                || (fragment.isLastFragment() != (fragment.fragmentIndex() == count - 1))) {
            return false;
        }
        const quint16 index = fragment.fragmentIndex();
        if (index >= count || seen[index]) {
            return false;
        }
        seen[index] = true;
        parts[index] = fragment.payload;
    }
    for (bool flag : seen) {
        if (!flag) {
            return false;
        }
    }
    GamePacket whole = first;
    whole.payload.clear();
    for (const QByteArray &part : parts) {
        whole.payload.append(part);
    }
    whole._fragmentIndex = 0;
    whole._isFragment = false;
    whole._isLastFragment = false;
    out = whole;
    return true;
}

} // namespace QH
