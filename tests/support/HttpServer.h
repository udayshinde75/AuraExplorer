#pragma once

#include <QHash>
#include <QList>
#include <QPair>
#include <QTcpServer>
#include <QUrl>

#include <functional>

namespace aura::test {

struct Request {
    QByteArray method;
    QByteArray target;
    QHash<QByteArray, QByteArray> headers;  // names in lower case
    QByteArray body;
    QString path() const { return QUrl(QString::fromLatin1(target)).path(); }
};

struct Response {
    int status = 200;
    QList<QPair<QByteArray, QByteArray>> headers;
    QByteArray body;
    int delayMs = 0;
    bool cutShort = false;  // promises more than it sends, then closes

    static Response html(const QByteArray& body) {
        return {200, {{"Content-Type", "text/html; charset=utf-8"}}, body};
    }
    static Response json(const QByteArray& body, int status = 200) {
        return {status, {{"Content-Type", "application/json"}}, body};
    }
    static Response redirect(const QByteArray& to) { return {302, {{"Location", to}}, {}}; }
};

/// A small HTTP server on 127.0.0.1 for tests. It serves tests/site, plus whatever is added with on().
class HttpServer : public QTcpServer {
public:
    using Handler = std::function<Response(const Request&)>;

    HttpServer();
    void on(const QString& path, Handler handler) { handlers_.insert(path, std::move(handler)); }
    QUrl url(const QString& path = QStringLiteral("/")) const;
    QString host() const { return QStringLiteral("127.0.0.1:%1").arg(serverPort()); }

    const QList<Request>& requests() const { return requests_; }
    int count(const QString& path) const;

private:
    void serve(QTcpSocket* socket);
    Response respond(const Request& request) const;

    QHash<QString, Handler> handlers_;
    QHash<QTcpSocket*, QByteArray> buffers_;
    QList<Request> requests_;
};

}  // namespace aura::test
