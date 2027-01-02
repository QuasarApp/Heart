/*
 * Copyright (C) 2018-2027 QuasarApp.
 * Distributed under the lgplv3 software license, see the accompanying
 * Everyone is permitted to copy and distribute verbatim copies
 * of this license document, but changing it is not allowed.
*/


#ifndef DATASENDER_H
#define DATASENDER_H

#include "async.h"
#include "heart_global.h"


class QAbstractSocket;
class QUdpSocket;

namespace QH {

class HostAddress;

/**
 * @brief The DataSender class this class create a queue for sendet data to network.
 */
class HEARTSHARED_EXPORT DataSender: public Async
{
    Q_OBJECT
public:
    DataSender(QThread *thread = nullptr);

    /**
     * @brief sendPackagePrivate This slot move send package to a main thread.
     * @param array Bytes to send.
     * @param target This is pointer of target socket.
     * @param await This option force wait for finishing data sending.
     */
    bool sendData(const QByteArray &array, void *target, bool await = false) const;

    /**
     * @brief sendDatagram writes one UDP datagram to @a target on the
     *        socket's owner thread and returns the actual write result.
     * @param array Datagram bytes.
     * @param socket UDP socket owned by this sender.
     * @param target Destination address and port.
     * @param await Wait for the write to finish when true.
     */
    bool sendDatagram(const QByteArray &array, QUdpSocket *socket,
                      const HostAddress &target, bool await = true) const;

private:

    /**
     * @brief sendDatagramPrivate Performs the UDP write on the owner thread.
     */
    bool sendDatagramPrivate(QByteArray array, QUdpSocket *socket,
                             const HostAddress &target) const;

    /**
     * @brief sendPackagePrivate This slot move send package to a main thread.
     * @param array Bytes to send
     * @param target - This is pointer of target socket
     */
    bool sendPackagePrivate(QByteArray array, void *target) const;
};
}
#endif // DATASENDER_H
