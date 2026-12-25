#pragma once

#include "aura/ai/ApiClient.h"
#include "aura/ai/PageContent.h"
#include "aura/settings/SettingsManager.h"

#include <QHash>
#include <QObject>
#include <QPointer>

#include <functional>
#include <optional>

namespace aura {

class DownloadManager;
class Tab;
class TabManager;

/// The assistant's side of one window: collects page content, sends requests, tracks the conversation.
/// Holds no widgets. One request runs at a time.
class AssistantSession : public QObject {
    Q_OBJECT
public:
    enum class Scope { Page, Library, General };
    Q_ENUM(Scope)

    AssistantSession(ApiClient& api, SettingsManager& settings, TabManager& tabs, QObject* parent = nullptr);
    ~AssistantSession() override;

    bool isBusy() const { return busy_; }
    Scope scope() const { return scope_; }
    void setScope(Scope scope);
    QString conversationId() const { return conversationId_; }

    void ask(const QString& question);
    /// `style` is one of the backend's summary styles: short, detailed, technical, key_points, ...
    void summarize(const QString& style, const QString& label, bool selectionOnly = false);
    void compare(const QList<int>& tabIds, const QString& focus);
    void research(const QList<int>& tabIds, const QString& question);
    void stop();

    /// Repeats the failed request with a provider the user has just approved.
    void retryWith(const QString& provider);
    /// Repeats the failed request with the user's consent, for this request only, to send private content.
    void retryWithConsent();
    void retry();

    void newConversation();
    void openConversation(const QString& id);

    using SaveCallback = std::function<void(const QString& message, bool ok)>;
    void savePage(SaveCallback callback);
    void saveSelection(SaveCallback callback);
    void saveAnswer(const Answer& answer, const QString& title, SaveCallback callback);
    void importPdf(const QString& path, const QUrl& source, SaveCallback callback);
    /// Imports the PDF shown in the current tab.
    void importCurrentPdf(SaveCallback callback);

signals:
    void busyChanged(bool busy);
    void scopeChanged(aura::AssistantSession::Scope scope);
    void questionAsked(const QString& text);
    void answerStarted(const aura::Answer& meta);
    void statusChanged(const QString& message);
    void tokenReceived(const QString& text);
    void answerFinished(const aura::Answer& answer);
    void answerStopped();
    void failed(const aura::ApiError& error);
    void conversationReset();
    void conversationLoaded(const QJsonObject& conversation);
    void librarySaved();

private:
    struct Request {
        QString path;
        QJsonObject body;
        QString provider;
        bool consent = false;
        bool startedAnew = false;  // the conversation was gone
        QJsonObject page;          // full content, kept in case the backend has forgotten the hash
        QByteArray pageDigest;     // key into knownPages_
    };

    void begin(const QString& label);
    void fail(const ApiError& error);
    void send();
    void withPage(std::function<void(PageContent)> use);
    void withDocument(std::function<void(QString)> use);
    void multiPage(const QList<int>& tabIds, const QString& path, const QJsonObject& body,
                   const QString& label);
    void save(const QJsonObject& body, SaveCallback callback);
    void setBusy(bool busy);
    QJsonObject common() const;

    ApiClient& api_;
    SettingsManager& settings_;
    TabManager& tabs_;
    QPointer<ApiStream> stream_;
    std::optional<Request> request_;
    QHash<QByteArray, QString> knownPages_;  // digest of sent content -> the backend's hash
    QHash<QString, QString> pdfDocuments_;   // address -> document id
    QString conversationId_;
    Scope scope_ = Scope::Page;
    bool busy_ = false;
    int generation_ = 0;
};

}  // namespace aura
