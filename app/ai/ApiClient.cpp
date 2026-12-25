#include "aura/ai/ApiClient.h"

#include <QFile>
#include <QHttpMultiPart>
#include <QNetworkProxy>
#include <QTimer>

namespace aura {

namespace {

ApiError notConfigured() {
    return {QStringLiteral("backend_unreachable"), QStringLiteral("The AI backend is not running."), {}, {}};
}

}  // namespace

ApiError errorFromReply(QNetworkReply& reply, const QByteArray& body) {
    const QJsonObject error =
        QJsonDocument::fromJson(body).object().value(QStringLiteral("error")).toObject();
    if (!error.isEmpty()) return ApiError::fromJson(error);
    const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status != 0 && status != 200) {  // 200 with an error is a connection that broke off
        return {QStringLiteral("http_%1").arg(status),
                QStringLiteral("The AI backend answered with HTTP status %1.").arg(status),
                {},
                {}};
    }
    return {
        QStringLiteral("backend_unreachable"),
        QStringLiteral("The connection to the AI backend was lost. The browser keeps working without it."),
        {},
        {}};
}

// ---- ApiStream -------------------------------------------------------------------------------------------

ApiStream::ApiStream(QNetworkReply* reply, QObject* parent) : QObject(parent), reply_(reply) {
    if (reply_ == nullptr) {
        // Report after the caller has had the chance to connect.
        QTimer::singleShot(0, this, [this] { fail(notConfigured()); });
        return;
    }
    reply_->setParent(this);
    connect(reply_, &QNetworkReply::readyRead, this, &ApiStream::read);
    connect(reply_, &QNetworkReply::finished, this, &ApiStream::finish);
}

ApiStream::~ApiStream() {
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
    }
}

void ApiStream::cancel() {
    ended_ = true;
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
    }
    deleteLater();
}

void ApiStream::fail(const ApiError& error) {
    if (ended_) return;
    ended_ = true;
    emit failed(error);
    deleteLater();
}

void ApiStream::read() {
    if (reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
        return;  // finish() reads it
    const QList<SseEvent> events = parser_.feed(reply_->readAll());
    for (const SseEvent& event : events) {
        if (ended_) return;
        const QJsonObject json = QJsonDocument::fromJson(event.data).object();
        if (event.name == "token") {
            emit token(json.value(QStringLiteral("text")).toString());
        } else if (event.name == "meta") {
            emit meta(Answer::fromJson(json));
        } else if (event.name == "status") {
            emit status(json.value(QStringLiteral("message")).toString());
        } else if (event.name == "done") {
            ended_ = true;
            emit done(Answer::fromJson(json));
            deleteLater();
        } else if (event.name == "error") {
            fail(ApiError::fromJson(json));
        }
    }
}

void ApiStream::finish() {
    if (ended_) return;
    read();
    if (ended_) return;
    fail(errorFromReply(*reply_, reply_->readAll()));
}

// ---- ApiClient -------------------------------------------------------------------------------------------

ApiClient::ApiClient(QObject* parent) : QObject(parent) {
    network_.setProxy(QNetworkProxy::NoProxy);  // loopback traffic must never reach a system proxy
    network_.setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
}

void ApiClient::setEndpoint(const QUrl& baseUrl, const QByteArray& token) {
    baseUrl_ = baseUrl;
    token_ = token;
}

void ApiClient::clearEndpoint() {
    baseUrl_.clear();
    token_.clear();
}

QNetworkRequest ApiClient::request(const QString& path) const {
    QNetworkRequest request(baseUrl_.resolved(QUrl(QStringLiteral("/api/v1/") + path)));
    request.setRawHeader("Authorization", "Bearer " + token_);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    return request;
}

QNetworkReply* ApiClient::handle(QNetworkReply* reply, QObject* context, Callback callback) {
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, context, [reply, callback = std::move(callback)] {
        if (reply->error() == QNetworkReply::OperationCanceledError) return;
        const QByteArray body = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            callback(errorFromReply(*reply, body));
            return;
        }
        const QJsonDocument json = QJsonDocument::fromJson(body);
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status != 200 || json.isNull()) {  // a redirect is not followed: it would carry the token along
            callback(ApiError{QStringLiteral("protocol"),
                              QStringLiteral("The AI backend sent an answer that AURA does not understand."),
                              {},
                              {}});
            return;
        }
        callback(json);
    });
    return reply;
}

QNetworkReply* ApiClient::get(const QString& path, QObject* context, Callback callback) {
    if (!isConfigured()) {
        QTimer::singleShot(0, context, [callback = std::move(callback)] { callback(notConfigured()); });
        return nullptr;
    }
    return handle(network_.get(request(path)), context, std::move(callback));
}

QNetworkReply* ApiClient::post(const QString& path, const QJsonObject& body, QObject* context,
                               Callback callback) {
    if (!isConfigured()) {
        QTimer::singleShot(0, context, [callback = std::move(callback)] { callback(notConfigured()); });
        return nullptr;
    }
    const QByteArray data = QJsonDocument(body).toJson(QJsonDocument::Compact);
    return handle(network_.post(request(path), data), context, std::move(callback));
}

QNetworkReply* ApiClient::remove(const QString& path, QObject* context, Callback callback) {
    if (!isConfigured()) {
        QTimer::singleShot(0, context, [callback = std::move(callback)] { callback(notConfigured()); });
        return nullptr;
    }
    return handle(network_.deleteResource(request(path)), context, std::move(callback));
}

QNetworkReply* ApiClient::uploadPdf(const QString& filePath, const QString& fileName, const QUrl& source,
                                    const QString& embeddingModel, QObject* context, Callback callback) {
    auto file = std::make_unique<QFile>(filePath);
    if (!isConfigured() || !file->open(QIODevice::ReadOnly)) {
        const ApiError error = isConfigured() ? ApiError{QStringLiteral("file_unreadable"),
                                                         QStringLiteral("The file cannot be opened."),
                                                         {},
                                                         {}}
                                              : notConfigured();
        QTimer::singleShot(0, context, [callback = std::move(callback), error] { callback(error); });
        return nullptr;
    }
    auto multipart = std::make_unique<QHttpMultiPart>(QHttpMultiPart::FormDataType);
    QString safeName = fileName;
    safeName.replace(QLatin1Char('"'), QLatin1Char('_')).remove(QLatin1Char('\r')).remove(QLatin1Char('\n'));
    QHttpPart part;
    part.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/pdf"));
    part.setRawHeader("Content-Disposition",
                      R"(form-data; name="file"; filename=")" + safeName.toUtf8() + '"');
    part.setBodyDevice(file.get());
    file.release()->setParent(multipart.get());
    multipart->append(part);
    const auto addField = [&multipart](const QByteArray& name, const QByteArray& value) {
        QHttpPart field;
        field.setRawHeader("Content-Disposition", "form-data; name=\"" + name + '"');
        field.setBody(value);
        multipart->append(field);
    };
    addField("url", source.toEncoded());
    addField("embedding_model", embeddingModel.toUtf8());

    QNetworkRequest upload = request(QStringLiteral("documents/import"));
    upload.setHeader(QNetworkRequest::ContentTypeHeader, QVariant());  // Qt adds the multipart boundary
    QNetworkReply* reply = network_.post(upload, multipart.get());
    multipart.release()->setParent(reply);
    return handle(reply, context, std::move(callback));
}

ApiStream* ApiClient::stream(const QString& path, const QJsonObject& body, QObject* parent) {
    if (!isConfigured()) return new ApiStream(nullptr, parent);
    QNetworkRequest streaming = request(path);
    streaming.setRawHeader("Accept", "text/event-stream");
    return new ApiStream(network_.post(streaming, QJsonDocument(body).toJson(QJsonDocument::Compact)),
                         parent);
}

}  // namespace aura
