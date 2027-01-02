/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#include "streampacket.h"

#include <crc/crchash.h>

#include <QDataStream>
#include <QIODevice>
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
/// (the frag tail is excluded - see the StreamPacket class doc).
quint16 calcCrc(const QByteArray &datagram) {
    QByteArray check = datagram;
    check[14] = '\0';
    check[15] = '\0';
    // Hash bytes [2, headerSize()+payloadSize): the whole datagram
    // minus the magic (2) and the frag tail.
    const int length = datagram.size() - 2 - static_cast<int>(StreamPacket::fragFieldSize());
    return static_cast<quint16>(qa_common::hash16(check.constData() + 2, length));
}

} // namespace

// Out-of-line definitions of the static constexpr members: on Windows the
// HEARTSHARED_EXPORT (Q_DECL_IMPORT) class suppresses the C++17 implicit
// inline definition, so an odr-use (e.g. QCOMPARE on Magic) in a consumer
// TU needs a real definition exported from libHeart (undefined reference
// to __imp__ZN2QH10StreamPacket5MagicE on MinGw otherwise).
constexpr quint16 StreamPacket::Magic;
constexpr quint8 StreamPacket::Version;
constexpr quint8 StreamPacket::RelayVersion;
constexpr quint8 StreamPacket::MaxVersion;
constexpr quint16 StreamPacket::AckCmd;

StreamPacket::StreamPacket() = default;

unsigned int StreamPacket::headerSize() {
    return 16;
}

unsigned int StreamPacket::fragFieldSize() {
    return 2;
}

unsigned int StreamPacket::fixedSize() {
    return headerSize() + fragFieldSize();
}

unsigned int StreamPacket::maxPayload() {
    return 1200 - fixedSize();
}

quint16 StreamPacket::maxFragmentIndex() {
    return 32766;
}

unsigned int StreamPacket::maxFragmentCount() {
    return 32767;
}

unsigned int StreamPacket::maxSplitPayload() {
    return maxFragmentCount() * maxPayload();
}

bool StreamPacket::isFragment() const {
    return _isFragment;
}

quint16 StreamPacket::fragmentIndex() const {
    return _fragmentIndex;
}

bool StreamPacket::isLastFragment() const {
    return _isFragment && _isLastFragment;
}

void StreamPacket::setFragment(quint16 index, bool isLast) {
    _fragmentIndex = index;
    _isFragment = true;
    _isLastFragment = isLast;
}

void StreamPacket::clearFragment() {
    _fragmentIndex = 0;
    _isFragment = false;
    _isLastFragment = false;
}

bool StreamPacket::isValid() const {
    return magic == Magic && version >= 1 && version <= MaxVersion
            && channel <= static_cast<quint8>(StreamChannel::Chat);
}

QDataStream &StreamPacket::toStream(QDataStream &stream) const {
    const QByteArray datagram = serialize();
    stream.writeRawData(datagram.constData(), datagram.size());
    return stream;
}

QDataStream &StreamPacket::fromStream(QDataStream &stream) {
    // A datagram is a whole device, not a field inside a larger stream:
    // consume everything the stream still has.
    if (!stream.device()) {
        return stream;
    }
    StreamPacket parsed;
    if (parseDatagram(stream.device()->readAll(), parsed)) {
        *this = parsed;
    } else {
        // StreamBase::fromBytes() asserts isValid() after fromStream(),
        // so a rejected datagram falls back to a default (valid) packet
        // here; the strict StreamPacket::fromBytes() is the API that
        // reports rejection.
        *this = StreamPacket();
    }
    return stream;
}

QByteArray StreamPacket::serialize() const {
    QByteArray out(static_cast<int>(fixedSize()) + payload.size(), '\0');
    putU16(out, 0, magic);
    out[2] = static_cast<char>(version);
    out[3] = static_cast<char>(channel);
    putU32(out, 4, session);
    putU32(out, 8, seq);
    putU16(out, 12, payloadCommand);
    out.replace(static_cast<int>(headerSize()), payload.size(), payload);
    // The CRC field is still zero here, so calcCrc() hashes exactly the
    // bytes the receiver hashes after zeroing the field back.
    putU16(out, 14, calcCrc(out));
    const quint16 frag = _isFragment
            ? static_cast<quint16>(((static_cast<unsigned int>(_fragmentIndex) + 1) << 1)
                                   | (_isLastFragment ? 1u : 0u))
            : quint16(0);
    putU16(out, static_cast<int>(headerSize()) + payload.size(), frag);
    return out;
}

bool StreamPacket::fromBytes(const QByteArray &in) {
    StreamPacket parsed;
    if (!parseDatagram(in, parsed)) {
        return false;
    }
    *this = parsed;
    return true;
}

bool StreamPacket::parseDatagram(const QByteArray &in, StreamPacket &out) {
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
    const quint8 channel = static_cast<quint8>(in[3]);
    if (channel > static_cast<quint8>(StreamChannel::Chat)) {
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
        // The encoding is ((index + 1) << 1) | isLast, so frag == 1
        // ((0 << 1) | 1) encodes no index at all and is invalid; the
        // CRC does not cover the frag tail, so it must be rejected here.
        if ((frag >> 1) == 0) {
            return false;
        }
        isFragment = true;
        isLast = (frag & 1) != 0;
        index = static_cast<quint16>((frag >> 1) - 1);
    }
    StreamPacket parsed;
    parsed.magic = getU16(in, 0);
    parsed.version = version;
    parsed.channel = channel;
    parsed.session = getU32(in, 4);
    parsed.seq = getU32(in, 8);
    parsed.payloadCommand = getU16(in, 12);
    parsed.crc = getU16(in, 14);
    parsed.payload = in.mid(static_cast<int>(headerSize()),
                            in.size() - static_cast<int>(fixedSize()));
    if (isFragment) {
        parsed.setFragment(index, isLast);
    }
    out = parsed;
    return true;
}

QVector<StreamPacket> StreamPacket::split(const StreamPacket &whole) {
    QVector<StreamPacket> result;
    if (whole.payload.size() > static_cast<int>(maxSplitPayload())) {
        // The frag field encodes ((index + 1) << 1) | isLast in 16 bits:
        // a payload needing more than maxFragmentCount() fragments cannot
        // be numbered and is rejected with an empty result (senders must
        // not wrap the fragment index).
        return result;
    }
    if (whole.payload.size() <= static_cast<int>(maxPayload())) {
        StreamPacket single = whole;
        single.clearFragment();
        result.append(single);
        return result;
    }
    const int count = (whole.payload.size() + static_cast<int>(maxPayload()) - 1)
            / static_cast<int>(maxPayload());
    result.reserve(count);
    for (int index = 0; index < count; ++index) {
        StreamPacket fragment = whole;
        const int offset = index * static_cast<int>(maxPayload());
        fragment.payload = whole.payload.mid(offset, static_cast<int>(maxPayload()));
        fragment.setFragment(static_cast<quint16>(index), index == count - 1);
        result.append(fragment);
    }
    return result;
}

bool StreamPacket::reassemble(const QVector<StreamPacket> &fragments, StreamPacket &out) {
    if (fragments.isEmpty()) {
        return false;
    }
    if (fragments.size() == 1 && !fragments.first().isFragment()) {
        out = fragments.first();
        out.clearFragment();
        return true;
    }
    const StreamPacket &first = fragments.first();
    if (!first.isFragment()) {
        return false;
    }
    // The count is defined by the fragment flagged last.
    quint16 count = 0;
    for (const StreamPacket &fragment : fragments) {
        if (fragment.isLastFragment()) {
            count = static_cast<quint16>(fragment.fragmentIndex() + 1);
        }
    }
    if (count == 0 || static_cast<int>(count) != fragments.size()) {
        return false;
    }
    QVector<QByteArray> parts(count);
    QVector<bool> seen(count, false);
    for (const StreamPacket &fragment : fragments) {
        if (!fragment.isFragment()
                || fragment.session != first.session || fragment.channel != first.channel
                || fragment.version != first.version || fragment.payloadCommand != first.payloadCommand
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
    StreamPacket whole = first;
    whole.payload.clear();
    for (const QByteArray &part : parts) {
        whole.payload.append(part);
    }
    whole.clearFragment();
    out = whole;
    return true;
}

} // namespace QH
