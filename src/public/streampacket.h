/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
 */

#ifndef STREAMPACKET_H
#define STREAMPACKET_H

#include "abstractdata.h"
#include "heart_global.h"

#include <QByteArray>
#include <QMetaType>
#include <QVector>
#include <QtGlobal>

namespace QH {

/**
 * @brief The StreamChannel enum - the section 3.4.3 channel semantics,
 *        frozen with the protocol v1 framing (docs/implementation-plans/03-04-01):
 *        the channel byte is at offset 3 of the datagram.
 */
enum class StreamChannel : quint8 {
    Snapshot = 0, //!< unreliable, in-order, latest-wins
    Input    = 1, //!< unreliable-ordered per session, held-state
    Meta     = 2, //!< reliable (ack + <=3 retransmits @50 ms), in-order
    Chat     = 3  //!< best-effort ordered
};

/**
 * @brief The StreamPacket class is the section 3.4.1 UDP stream-channel framing
 *        (issue #272, milestone M2, docs/implementation-plans/04-05):
 *
 * @code
 * offset size  field
 * 0      2     magic        0x4543 ("EC")
 * 2      1     version      protocol version (currently 1, 2 = relay)
 * 3      1     channel      QH::StreamChannel
 * 4      4     session      32-bit session id (0 = server->all broadcast)
 * 8      4     seq          per-(session,channel) 32-bit sequence
 * 12     2     cmd          package command = QH_PACKAGE hash16
 * 14     2     crc16        qa_common::hash16 over bytes [2..16+payload)
 * 16     n     payload      AbstractData::toBytes()
 * 16+n   2     frag         0 = single packet, else ((index+1) << 1) | isLast
 * @endcode
 *
 * The frag encoding carries the index (up to 32766 fragments) and a
 * last-fragment flag instead of a count: a 300 KB payload needs 260
 * fragments, which a count byte cannot express. The count is inferred
 * from the last fragment's index.
 *
 * The CRC range is the only implementable reading of the spec's
 * "[2..len)": the CRC field itself is hashed as zero and the frag tail
 * is excluded (both on send and on verify), otherwise the value would
 * be self-referential. This matches the verified demo stand-in
 * (EcliptcaDemoMultiplayerP1, issue #268).
 *
 * `maxPayload()` is 1200 - 18 = **1182**: the fixed part of a datagram
 * is 16 header bytes + 2 frag bytes. `split()` cuts a payload over that
 * budget into numbered fragments that all share the whole packet's
 * (session, channel, seq, cmd); `reassemble()` rebuilds it.
 *
 * The payload is the serialized `QH::PKG::AbstractData` (`toBytes()`);
 * the cmd is its `QH_PACKAGE` hash16. Use `StreamUdpSocket::sendData()`
 * to build a packet from an AbstractData and `StreamPacketParser` to
 * rebuild one from a received packet, so the Heart `Package` header /
 * hash validation is shared with the TCP path.
 *
 * StreamPacket derives from `QH::PKG::AbstractData` (and therefore
 * `QH::StreamBase`): `toBytes()` / `fromBytes()` (the `StreamBase`
 * interface) serialize the datagram, with `fromStream()` /
 * `toStream()` writing the fixed binary layout above through raw
 * reads/writes (not the typed `QDataStream` operators, which would
 * add length prefixes and break the framing). `QH_PACKAGE("StreamPacket")`
 * supplies the AbstractData command interface; `payloadCommand` is the
 * application package command carried at wire offset 12. The strict
 * `fromBytes(const QByteArray &)` below hides `StreamBase::fromBytes`
 * on purpose: it returns false and leaves *this unchanged on a bad
 * datagram instead of asserting, which is what the UDP receive path
 * needs.
 */
class HEARTSHARED_EXPORT StreamPacket : public PKG::AbstractData {
    QH_PACKAGE("StreamPacket")
public:
    /// The section 3.4.1 magic, "EC" @ offset 0.
    static constexpr quint16 Magic = 0x4543;
    /// The current protocol version @ offset 2.
    static constexpr quint8 Version = 1;
    /// Relay-mode version (section 3.9.5): version >= 2 carries relay semantics.
    static constexpr quint8 RelayVersion = 2;
    /// The largest version `fromBytes()` accepts.
    static constexpr quint8 MaxVersion = RelayVersion;
    /// The command of an ack datagram (Meta channel, payload = u32 seq).
    static constexpr quint16 AckCmd = 0xFFFE;

    /// Bytes before the payload (magic .. crc).
    static constexpr unsigned int headerSize() { return 16; }
    /// The frag field after the payload.
    static constexpr unsigned int fragFieldSize() { return 2; }
    /// The fixed part of a datagram: header + frag field.
    static constexpr unsigned int fixedSize() { return headerSize() + fragFieldSize(); }
    /// MTU-safe payload budget: 1200 - 18 = 1182.
    static constexpr unsigned int maxPayload() { return 1200 - fixedSize(); }
    /// Largest fragment index the 16-bit frag field can encode: the
    /// encoding ((index + 1) << 1) | isLast must fit in a quint16, so
    /// index + 1 <= 32767 and the largest index is 32766.
    static constexpr quint16 maxFragmentIndex() { return 32766; }
    /// Largest number of fragments split() can encode (indices 0..32766).
    static constexpr unsigned int maxFragmentCount() { return 32767; }
    /// Largest payload split() accepts: maxFragmentCount() * maxPayload().
    /// A larger payload cannot be numbered with the 16-bit frag field and
    /// split() rejects it (an empty result) instead of wrapping the index.
    static constexpr unsigned int maxSplitPayload() {
        return maxFragmentCount() * maxPayload();
    }

    quint16 magic = Magic;
    quint8 version = Version;
    quint8 channel = 0; //!< QH::StreamChannel
    quint32 session = 0;
    quint32 seq = 0;
    quint16 payloadCommand = 0; //!< application package command (wire offset 12)
    quint16 crc = 0;
    QByteArray payload;

    StreamPacket() = default;

    /**
     * @brief isValid true when the header fields hold a plausible
     *        datagram (magic, supported version, known channel) - the
     *        `StreamBase` / `iVO` interface. CRC and length are checked
     *        by `fromBytes()`, not here.
     */
    bool isValid() const override;

    /**
     * @brief fromBytes parses one datagram; rejects a bad magic, an
     *        unsupported version, an unknown channel, a short datagram
     *        or a CRC mismatch. On failure *this is left unchanged.
     *        Hides `StreamBase::fromBytes()` (which asserts on parse
     *        errors) in favour of this strict, non-throwing form.
     * @return true on success.
     */
    bool fromBytes(const QByteArray &in);

    /// @brief isFragment true when this packet is one of several fragments.
    bool isFragment() const { return _isFragment; }

    /// @brief fragmentIndex 0-based index of this fragment (0 for single).
    quint16 fragmentIndex() const { return _fragmentIndex; }

    /// @brief isLastFragment true for the final fragment of a split.
    bool isLastFragment() const { return _isFragment && _isLastFragment; }

    /**
     * @brief setFragment marks this packet as fragment @a index of a
     *        split, @a isLast for the final fragment. Used by split()
     *        and by the reassembly buffer in StreamUdpSocket.
     */
    void setFragment(quint16 index, bool isLast) {
        _fragmentIndex = index;
        _isFragment = true;
        _isLastFragment = isLast;
    }

    /// @brief clearFragment marks this packet as a single (unfragmented) packet.
    void clearFragment() {
        _fragmentIndex = 0;
        _isFragment = false;
        _isLastFragment = false;
    }

    /**
     * @brief split cuts `whole` into datagrams of at most `maxPayload()`
     *        payload bytes, all sharing its (session, channel, seq, cmd).
     *        A payload that already fits yields a single (unfragmented)
     *        packet.
     */
    static QVector<StreamPacket> split(const StreamPacket &whole);

    /**
     * @brief reassemble rebuilds the whole packet from its fragments:
     *        they must share (session, channel, version, cmd), cover
     *        indices 0..last-1 exactly once, and include the fragment
     *        flagged last (whose index defines the fragment count).
     * @return true on success (*out is the whole packet).
     */
    static bool reassemble(const QVector<StreamPacket> &fragments, StreamPacket &out);

protected:
    // StreamBase interface: the fixed binary layout above, written as
    // raw bytes (see the class doc). toStream() builds the datagram
    // (including the CRC) and writes it raw; fromStream() consumes the
    // remaining bytes of the stream's device as one datagram.
    QDataStream &fromStream(QDataStream &stream) override;
    QDataStream &toStream(QDataStream &stream) const override;

private:
    /// @brief serialize builds the wire datagram (CRC computed).
    QByteArray serialize() const;
    /// @brief parseDatagram fills @a out from one datagram, or returns false.
    static bool parseDatagram(const QByteArray &in, StreamPacket &out);

    quint16 _fragmentIndex = 0;
    bool _isFragment = false;
    bool _isLastFragment = false;
};

} // namespace QH

Q_DECLARE_METATYPE(QH::StreamPacket)

#endif // STREAMPACKET_H
