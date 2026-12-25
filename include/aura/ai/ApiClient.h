#pragma once

#include "aura/ai/ApiTypes.h"
#include "aura/ai/SseParser.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QUrl>

#include <functional>

namespace aura {

/// A streaming answer. Deletes itself after `done` or `failed`. cancel() ends it without either signal; the
/// closed connection makes the backend stop the model.
class ApiStream : public QObject {
    Q_OBJECT
public:
    ApiStream(QNetworkReply* reply, QObject* parent);
    ~ApiStream() override;
    void cancel();

signals:
    void meta(const aura::Answer& answer);
    void status(const QString& message);
    void token(const QString& text);
    void done(const aura::Answer& answer);
    void failed(const aura::ApiError& error);

private:
    void read();
    void finish();
    void fail(const ApiError& error);

    QPointer<QNetworkReply> reply_;
    SseParser parser_;
    bool ended_ = false;
};

/// HTTP client for the local backend. Everything is asynchronous.
class ApiClient : public QObject {
    Q_OBJECT
public:
    using Callback = std::function<void(const Expected<QJsonDocument>&)>;

    explicit ApiClient(QObject* parent = nullptr);

    void setEndpoint(const QUrl& baseUrl, const QByteArray& token);
    void clearEndpoint();
    bool isConfigured() const { return !token_.isEmpty(); }

    /// The callback runs unless `context` is destroyed first. The returned reply can be aborted.
    QNetworkReply* get(const QString& path, QObject* context, Callback callback);
    QNetworkReply* post(const QString& path, const QJsonObject& body, QObject* context, Callback callback);
    QNetworkReply* remove(const QString& path, QObject* context, Callback callback);
    QNetworkReply* uploadPdf(const QString& filePath, const QString& fileName, const QUrl& source,
                             const QString& embeddingModel, QObject* context, Callback callback);
    ApiStream* stream(const QString& path, const QJsonObject& body, QObject* parent);

private:
    QNetworkRequest request(const QString& path) const;
    QNetworkReply* handle(QNetworkReply* reply, QObject* context, Callback callback);

    QNetworkAccessManager network_;
    QUrl baseUrl_;
    QByteArray token_;
};

/// The error in a finished reply: the backend's own if it sent one, otherwise a description of the failure.
ApiError errorFromReply(QNetworkReply& reply, const QByteArray& body);

}  // namespace aura
