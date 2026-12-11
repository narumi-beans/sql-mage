#include "db/LoopbackConnect.h"

#ifndef Q_OS_WIN

std::optional<QString> connectLoopback(QAbstractSocket *, const QString &, quint16, int)
{
    return std::nullopt;  // elsewhere a refused connection is answered at once
}

#else

#include <QAbstractSocket>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QHostInfo>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>

namespace {

// The address as a sockaddr; returns its length.
int toSockaddr(const QHostAddress &a, quint16 port, sockaddr_storage *storage)
{
    *storage = {};
    if (a.protocol() == QAbstractSocket::IPv6Protocol) {
        auto *in6 = reinterpret_cast<sockaddr_in6 *>(storage);
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons(port);
        const Q_IPV6ADDR bytes = a.toIPv6Address();
        memcpy(&in6->sin6_addr, bytes.c, 16);
        return sizeof(sockaddr_in6);
    }
    auto *in4 = reinterpret_cast<sockaddr_in *>(storage);
    in4->sin_family = AF_INET;
    in4->sin_port = htons(port);
    in4->sin_addr.s_addr = htonl(a.toIPv4Address());
    return sizeof(sockaddr_in);
}

// A connected socket, or INVALID_SOCKET with the Winsock error in *code.
SOCKET connectOne(const QHostAddress &a, quint16 port, qint64 timeoutMs, int *code)
{
    sockaddr_storage storage;
    const int length = toSockaddr(a, port, &storage);
    const SOCKET s = ::socket(storage.ss_family, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        *code = WSAGetLastError();
        return INVALID_SOCKET;
    }
    TCP_INITIAL_RTO_PARAMETERS rto{TCP_INITIAL_RTO_UNSPECIFIED_RTT, TCP_INITIAL_RTO_NO_SYN_RETRANSMISSIONS};
    DWORD returned = 0;
    // Best effort: without it the connection still works, only slower to fail.
    (void)WSAIoctl(s, SIO_TCP_INITIAL_RTO, &rto, sizeof(rto), nullptr, 0, &returned, nullptr, nullptr);
    u_long nonBlocking = 1;
    ioctlsocket(s, FIONBIO, &nonBlocking);
    *code = 0;
    if (::connect(s, reinterpret_cast<const sockaddr *>(&storage), length) == SOCKET_ERROR) {
        *code = WSAGetLastError();
        if (*code == WSAEWOULDBLOCK) {
            fd_set writable, failed;
            FD_ZERO(&writable);
            FD_ZERO(&failed);
            FD_SET(s, &writable);
            FD_SET(s, &failed);
            timeval wait{long(timeoutMs / 1000), long(timeoutMs % 1000) * 1000};
            if (::select(0, nullptr, &writable, &failed, &wait) == 0) {
                *code = WSAETIMEDOUT;
            } else if (FD_ISSET(s, &failed)) {
                int size = sizeof(*code);
                getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(code), &size);
                if (*code == 0)
                    *code = WSAECONNREFUSED;
            } else {
                *code = 0;
            }
        }
    }
    if (*code == 0)
        return s;
    closesocket(s);
    return INVALID_SOCKET;
}

// Qt's own wording, which QAbstractSocket would have given.
QString describe(int code)
{
    if (code == WSAECONNREFUSED)
        return QCoreApplication::translate("QNativeSocketEngine", "Connection refused");
    if (code == WSAETIMEDOUT)
        return QCoreApplication::translate("QNativeSocketEngine", "Network operation timed out");
    return qt_error_string(code);
}

} // namespace

std::optional<QString> connectLoopback(QAbstractSocket *socket, const QString &host, quint16 port, int timeoutMs)
{
    QHostAddress literal;
    const QList<QHostAddress> addresses =
        literal.setAddress(host) ? QList<QHostAddress>{literal} : QHostInfo::fromName(host).addresses();
    if (addresses.isEmpty())
        return std::nullopt;
    for (const QHostAddress &a : addresses)
        if (!a.isLoopback())
            return std::nullopt;
    // Qt starts Winsock only once it opens a socket of its own; it may not have yet.
    static const int started = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data);
    }();
    if (started != 0)
        return qt_error_string(started);
    QElapsedTimer clock;
    clock.start();
    int code = 0;
    for (const QHostAddress &a : addresses) {
        const SOCKET s = connectOne(a, port, qMax<qint64>(0, timeoutMs - clock.elapsed()), &code);
        if (s == INVALID_SOCKET)
            continue;
        if (!socket->setSocketDescriptor(qintptr(s))) {
            closesocket(s);
            return socket->errorString();
        }
        return QString();
    }
    return describe(code);
}

#endif
