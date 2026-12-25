#include "HttpServer.h"

#include <QFile>
#include <QTcpSocket>
#include <QTimer>

#include <algorithm>

namespace aura::test {

HttpServer::HttpServer() {
    listen(QHostAddress::LocalHost);
    connect(this, &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket* socket = nextPendingConnection()) {
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { serve(socket); });
            connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                buffers_.remove(socket);
                socket->deleteLater();
            });
        }
    });
}

QUrl HttpServer::url(const QString& path) const {
    return QUrl(QStringLiteral("http://") + host() + path);
}

int HttpServer::count(const QString& path) const {
    return int(std::count_if(requests_.begin(), requests_.end(),
                             [&](const Request& r) { return r.path() == path; }));
}

void HttpServer::serve(QTcpSocket* socket) {
    QByteArray& buffer = buffers_[socket];
    buffer += socket->readAll();
    const qsizetype end = buffer.indexOf("\r\n\r\n");
    if (end < 0) return;
    Request request;
    const QList<QByteArray> lines = buffer.left(end).split('\n');
    const QList<QByteArray> first = lines.first().trimmed().split(' ');
    request.method = first.value(0);
    request.target = first.value(1);
    for (const QByteArray& line : lines.mid(1)) {
        const qsizetype colon = line.indexOf(':');
        request.headers.insert(line.left(colon).toLower(), line.mid(colon + 1).trimmed());
    }
    const qsizetype length = request.headers.value("content-length").toLongLong();
    if (buffer.size() < end + 4 + length) return;
    request.body = buffer.mid(end + 4, length);
    buffer.clear();
    requests_.append(request);

    const Response response = respond(request);
    QTimer::singleShot(response.delayMs, socket, [socket, response, head = request.method == "HEAD"] {
        QByteArray out = "HTTP/1.1 " + QByteArray::number(response.status) + " X\r\n";
        for (const auto& [name, value] : response.headers) out += name + ": " + value + "\r\n";
        const qsizetype promised = response.body.size() + (response.cutShort ? 1000 : 0);
        out += "Content-Length: " + QByteArray::number(promised) + "\r\nConnection: close\r\n\r\n";
        socket->write(head ? out : out + response.body);
        socket->disconnectFromHost();
    });
}

Response HttpServer::respond(const Request& request) const {
    const QString path = request.path();
    if (const auto handler = handlers_.value(path)) return handler(request);
    QFile file(QStringLiteral(AURA_TEST_DIR "/site") + path);
    if (path.contains(QLatin1String("..")) || !file.open(QIODevice::ReadOnly))
        return {404, {{"Content-Type", "text/plain"}}, "not found"};
    return Response::html(file.readAll());
}

}  // namespace aura::test
