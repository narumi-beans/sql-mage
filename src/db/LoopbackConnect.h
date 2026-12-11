#pragma once

#include <QString>
#include <QtGlobal>
#include <optional>

class QAbstractSocket;

// Windows answers a refused connection only after sending the SYN twice more, about 2 s per
// address, and "localhost" tries ::1 and then 127.0.0.1. On the loopback interface no packet
// is lost, so the retries only delay the answer.
//
// Connects `socket` to host:port without those retries when every address of host is
// loopback. nullopt when that does not apply (another system, or a host that is not
// loopback): connect the socket as usual then. Otherwise an empty string once connected, or
// why it could not connect.
std::optional<QString> connectLoopback(QAbstractSocket *socket, const QString &host, quint16 port, int timeoutMs);
