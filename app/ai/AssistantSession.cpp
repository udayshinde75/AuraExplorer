#include "aura/ai/AssistantSession.h"

#include "aura/browser/BrowserContext.h"
#include "aura/browser/DownloadManager.h"
#include "aura/common/Text.h"
#include "aura/common/UrlUtils.h"
#include "aura/tabs/TabManager.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonArray>

#include <memory>

namespace aura {

namespace {

QByteArray digestOf(PageContent page) {
    page.selection.clear();
    return QCryptographicHash::hash(QJsonDocument(page.toJson()).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256);
}

QString addressKey(const QUrl& url) {
    return QString::fromUtf8(url.adjusted(QUrl::RemoveFragment).toEncoded());
}

}  // namespace

AssistantSession::AssistantSession(ApiClient& api, SettingsManager& settings, TabManager& tabs,
                                   QObject* parent)
    : QObject(parent), api_(api), settings_(settings), tabs_(tabs) {}

AssistantSession::~AssistantSession() = default;

void AssistantSession::setScope(Scope scope) {
    if (scope_ == scope) return;
    scope_ = scope;
    emit scopeChanged(scope);
}

void AssistantSession::setBusy(bool busy) {
    if (busy_ == busy) return;
    busy_ = busy;
    emit busyChanged(busy);
}

void AssistantSession::begin(const QString& label) {
    ++generation_;
    request_.reset();
    setBusy(true);
    emit questionAsked(label);
}

void AssistantSession::fail(const ApiError& error) {
    setBusy(false);
    emit failed(error);
}

QJsonObject AssistantSession::common() const {
    QJsonObject body{{QStringLiteral("ephemeral"), tabs_.context().isPrivate()}};
    if (!conversationId_.isEmpty()) body.insert(QStringLiteral("conversation_id"), conversationId_);
    return body;
}

// ---- page content ----------------------------------------------------------------------------------------

void AssistantSession::withPage(std::function<void(PageContent)> use) {
    Tab* tab = tabs_.current();
    if (tab == nullptr || url::isInternal(tab->url())) {
        fail({QStringLiteral("no_page"),
              tr("Open a web page first, or switch the assistant to General."),
              {},
              {}});
        return;
    }
    emit statusChanged(tr("Reading the page"));
    tab->extractor().extract(this, [this, generation = generation_,
                                    use = std::move(use)](const std::optional<PageContent>& content) {
        if (generation != generation_) return;
        if (!content || content->isEmpty()) {
            fail({QStringLiteral("no_content"), tr("This page has no readable text."), {}, {}});
            return;
        }
        PageContent page = *content;
        page.isPrivate = page.isPrivate || tabs_.context().isPrivate();
        use(page);
    });
}

void AssistantSession::withDocument(std::function<void(QString)> use) {
    const Tab* tab = tabs_.current();
    const QString key = addressKey(tab->url());
    if (const QString known = pdfDocuments_.value(key); !known.isEmpty()) {
        use(known);
        return;
    }
    api_.get(
        QStringLiteral("documents?kind=pdf&limit=1000"), this,
        [this, key, generation = generation_, use = std::move(use)](const Expected<QJsonDocument>& reply) {
            if (generation != generation_) return;
            if (const auto* error = std::get_if<ApiError>(&reply)) {
                fail(*error);
                return;
            }
            const QJsonArray documents = std::get<QJsonDocument>(reply).array();
            for (const QJsonValue& value : documents) {
                const QJsonObject document = value.toObject();
                if (document.value(QStringLiteral("url")).toString() == key) {
                    const QString id = document.value(QStringLiteral("id")).toString();
                    pdfDocuments_.insert(key, id);
                    use(id);
                    return;
                }
            }
            // Importing stores a copy in the library, so it is the user's decision.
            fail({QStringLiteral("pdf_not_imported"),
                  tr("This is a PDF. To read it, AURA has to import it into your library first."),
                  {},
                  {}});
        });
}

// ---- requests --------------------------------------------------------------------------------------------

void AssistantSession::ask(const QString& question) {
    if (busy_ || question.trimmed().isEmpty()) return;
    begin(question);
    const auto askLibrary = [this, question](const QStringList& documents) {
        QJsonObject body = common();
        body.insert(QStringLiteral("question"), question);
        body.insert(QStringLiteral("document_ids"), QJsonArray::fromStringList(documents));
        body.insert(QStringLiteral("stream"), true);
        request_ = Request{QStringLiteral("documents/query"), body, {}, false, false, {}, {}};
        send();
    };
    if (scope_ == Scope::Library) {
        askLibrary({});
        return;
    }
    QJsonObject body = common();
    body.insert(QStringLiteral("message"), question);
    if (scope_ == Scope::General) {
        request_ = Request{QStringLiteral("chat/stream"), body, {}, false, false, {}, {}};
        send();
        return;
    }
    const Tab* tab = tabs_.current();
    if (tab == nullptr) {
        withPage({});
        return;
    }
    tab->extractor().isPdf(this, [this, body, question, askLibrary, generation = generation_](bool pdf) {
        if (generation != generation_) return;
        if (pdf) {
            withDocument([askLibrary](const QString& id) { askLibrary({id}); });
            return;
        }
        withPage([this, body](const PageContent& page) mutable {
            Request request{
                QStringLiteral("chat/stream"), body, {}, false, false, page.toJson(), digestOf(page)};
            const QString known = knownPages_.value(request.pageDigest);
            if (!known.isEmpty() && page.selection.isEmpty()) {
                request.body.insert(QStringLiteral("page_hash"), known);
            } else {
                request.body.insert(QStringLiteral("page"), request.page);
            }
            request_ = request;
            send();
        });
    });
}

void AssistantSession::summarize(const QString& style, const QString& label, bool selectionOnly) {
    if (busy_) return;
    begin(label);
    QJsonObject body = common();
    body.insert(QStringLiteral("style"), style);
    body.insert(QStringLiteral("stream"), true);
    Tab* tab = tabs_.current();
    if (tab == nullptr) {
        withPage({});
        return;
    }
    tab->extractor().isPdf(this, [this, body, selectionOnly, generation = generation_](bool pdf) mutable {
        if (generation != generation_) return;
        if (pdf) {
            withDocument([this, body](const QString& id) mutable {
                body.insert(QStringLiteral("document_id"), id);
                request_ = Request{QStringLiteral("summarize"), body, {}, false, false, {}, {}};
                send();
            });
            return;
        }
        withPage([this, body, selectionOnly](const PageContent& page) mutable {
            if (selectionOnly && page.selection.trimmed().isEmpty()) {
                fail({QStringLiteral("no_selection"), tr("Select some text on the page first."), {}, {}});
                return;
            }
            body.insert(QStringLiteral("use_selection"), selectionOnly);
            body.insert(QStringLiteral("page"), page.toJson());
            request_ =
                Request{QStringLiteral("summarize"), body, {}, false, false, page.toJson(), digestOf(page)};
            send();
        });
    });
}

void AssistantSession::compare(const QList<int>& tabIds, const QString& focus) {
    const QString label = focus.trimmed().isEmpty()
                              ? tr("Compare %1").arg(counted(tabIds.size(), "page"))
                              : tr("Compare %1: %2").arg(counted(tabIds.size(), "page"), focus);
    multiPage(tabIds, QStringLiteral("compare"), {{QStringLiteral("focus"), focus}}, label);
}

void AssistantSession::research(const QList<int>& tabIds, const QString& question) {
    multiPage(tabIds, QStringLiteral("research"), {{QStringLiteral("question"), question}}, question);
}

void AssistantSession::multiPage(const QList<int>& tabIds, const QString& path, const QJsonObject& extra,
                                 const QString& label) {
    if (busy_ || tabIds.isEmpty()) return;
    begin(label);
    emit statusChanged(tr("Reading %1").arg(counted(tabIds.size(), "page")));

    struct Collected {
        QHash<int, PageContent> pages;
        QStringList unreadable;
        qsizetype open = 0;
    };
    auto collected = std::make_shared<Collected>();
    collected->open = tabIds.size();
    const auto complete = [this, collected, tabIds, path, extra, generation = generation_] {
        if (--collected->open > 0 || generation != generation_) return;
        QJsonArray pages;
        for (const int id : tabIds) {
            if (collected->pages.contains(id)) pages.append(collected->pages.value(id).toJson());
        }
        if (pages.size() < (path == QLatin1String("compare") ? 2 : 1)) {
            fail({QStringLiteral("no_content"),
                  tr("Too few of the selected pages could be read. Not readable: %1.")
                      .arg(collected->unreadable.join(QStringLiteral(", "))),
                  {},
                  {}});
            return;
        }
        QJsonObject body = common();
        for (auto it = extra.begin(); it != extra.end(); ++it) body.insert(it.key(), it.value());
        body.insert(QStringLiteral("pages"), pages);
        body.insert(QStringLiteral("stream"), true);
        request_ = Request{path, body, {}, false, false, {}, {}};
        send();
        if (!collected->unreadable.isEmpty()) {
            emit statusChanged(tr("Not readable: %1").arg(collected->unreadable.join(QStringLiteral(", "))));
        }
    };
    const auto read = [this, collected, complete](Tab* tab) {
        tab->extractor().extract(this, [this, tab = QPointer(tab), collected,
                                        complete](const std::optional<PageContent>& content) {
            if (tab && content && !content->isEmpty()) {
                PageContent page = *content;
                page.selection.clear();  // a stray selection must not take half of the context
                page.isPrivate = page.isPrivate || tabs_.context().isPrivate();
                collected->pages.insert(tab->id(), page);
            } else {
                collected->unreadable << (tab ? tab->title() : tr("closed tab"));
            }
            complete();
        });
    };
    for (const int id : tabIds) {
        Tab* tab = tabs_.byId(id);
        if (tab == nullptr) {
            collected->unreadable << tr("closed tab");
            complete();
        } else if (tab->isPending() || tab->isLoading()) {
            // A restored tab has not loaded anything yet.
            connect(tab, &Tab::loadEnded, this, [read, tab] { read(tab); }, Qt::SingleShotConnection);
            tab->loadPending();
        } else {
            read(tab);
        }
    }
}

void AssistantSession::send() {
    QJsonObject body = request_->body;
    QJsonObject ai = settings_.ai().toJson(request_->provider);
    if (request_->consent) ai.insert(QStringLiteral("allow_private_to_cloud"), true);
    body.insert(QStringLiteral("ai"), ai);
    setBusy(true);
    emit statusChanged(tr("Waiting for the model"));
    stream_ = api_.stream(request_->path, body, this);
    connect(stream_, &ApiStream::meta, this, [this](const Answer& meta) {
        conversationId_ = meta.conversationId;
        if (!meta.pageHash.isEmpty() && !request_->pageDigest.isEmpty()) {
            knownPages_.insert(request_->pageDigest, meta.pageHash);
        }
        emit answerStarted(meta);
    });
    connect(stream_, &ApiStream::status, this, &AssistantSession::statusChanged);
    connect(stream_, &ApiStream::token, this, &AssistantSession::tokenReceived);
    connect(stream_, &ApiStream::done, this, [this](Answer answer) {
        conversationId_ = answer.conversationId;
        if (request_->startedAnew) {
            answer.warnings << tr(
                "The earlier conversation is no longer available. This answer does not take it into "
                "account.");
        }
        setBusy(false);
        emit answerFinished(answer);
    });
    connect(stream_, &ApiStream::failed, this, [this](const ApiError& error) {
        if (error.code == QLatin1String("page_context_required") && !request_->page.isEmpty()) {
            // The backend was restarted or its cache is full: send the page itself.
            knownPages_.remove(request_->pageDigest);
            request_->body.remove(QStringLiteral("page_hash"));
            request_->body.insert(QStringLiteral("page"), request_->page);
            send();
            return;
        }
        if (error.code == QLatin1String("not_found") &&
            request_->body.contains(QStringLiteral("conversation_id"))) {
            // Deleted meanwhile, or from a private window: those live in the backend's memory only and are
            // gone when it restarts. The question still deserves an answer.
            request_->body.remove(QStringLiteral("conversation_id"));
            request_->startedAnew = true;
            send();
            return;
        }
        fail(error);
    });
}

void AssistantSession::stop() {
    if (!busy_) return;
    ++generation_;
    if (stream_) stream_->cancel();
    setBusy(false);
    emit answerStopped();
}

void AssistantSession::retry() {
    if (request_ && !busy_) send();
}

void AssistantSession::retryWith(const QString& provider) {
    if (!request_ || busy_) return;
    request_->provider = provider;
    send();
}

void AssistantSession::retryWithConsent() {
    if (!request_ || busy_) return;
    request_->consent = true;
    send();
}

// ---- conversations ---------------------------------------------------------------------------------------

void AssistantSession::newConversation() {
    stop();
    ++generation_;
    request_.reset();
    conversationId_.clear();
    emit conversationReset();
}

void AssistantSession::openConversation(const QString& id) {
    newConversation();
    api_.get(QStringLiteral("conversations/") + id, this,
             [this, id, generation = generation_](const Expected<QJsonDocument>& reply) {
                 if (generation != generation_) return;
                 if (const auto* error = std::get_if<ApiError>(&reply)) {
                     emit failed(*error);
                     return;
                 }
                 conversationId_ = id;
                 emit conversationLoaded(std::get<QJsonDocument>(reply).object());
             });
}

// ---- library ---------------------------------------------------------------------------------------------

void AssistantSession::save(const QJsonObject& body, SaveCallback callback) {
    QJsonObject request = body;
    request.insert(QStringLiteral("embedding_model"), settings_.ai().embeddingModel);
    api_.post(QStringLiteral("knowledge/save"), request, this,
              [this, callback = std::move(callback)](const Expected<QJsonDocument>& reply) {
                  if (const auto* error = std::get_if<ApiError>(&reply)) {
                      callback(error->message, false);
                      return;
                  }
                  const QJsonObject result = std::get<QJsonDocument>(reply).object();
                  const QJsonArray warnings = result.value(QStringLiteral("warnings")).toArray();
                  QString message = result.value(QStringLiteral("created")).toBool()
                                        ? tr("Saved to your library.")
                                        : tr("This is already in your library.");
                  if (!warnings.isEmpty()) message += QLatin1Char(' ') + warnings.first().toString();
                  emit librarySaved();
                  callback(message, true);
              });
}

void AssistantSession::savePage(SaveCallback callback) {
    Tab* tab = tabs_.current();
    if (tab == nullptr || url::isInternal(tab->url())) {
        callback(tr("There is no page to save."), false);
        return;
    }
    tab->extractor().isPdf(this, [this, callback = std::move(callback), tab = QPointer(tab)](bool pdf) {
        if (!tab) return;
        if (pdf) {
            importCurrentPdf(callback);
            return;
        }
        tab->extractor().extract(this, [this, callback](const std::optional<PageContent>& content) {
            if (!content || content->isEmpty()) {
                callback(tr("This page has no readable text to save."), false);
                return;
            }
            save({{QStringLiteral("kind"), QStringLiteral("webpage")},
                  {QStringLiteral("page"), content->toJson()}},
                 callback);
        });
    });
}

void AssistantSession::saveSelection(SaveCallback callback) {
    Tab* tab = tabs_.current();
    if (tab == nullptr) {
        callback(tr("There is no page."), false);
        return;
    }
    tab->extractor().extract(
        this, [this, callback = std::move(callback)](const std::optional<PageContent>& content) {
            if (!content || content->selection.trimmed().isEmpty()) {
                callback(tr("Select some text on the page first."), false);
                return;
            }
            const QJsonObject page = content->toJson();
            save({{QStringLiteral("kind"), QStringLiteral("selection")},
                  {QStringLiteral("title"), content->title},
                  {QStringLiteral("url"), page.value(QStringLiteral("url"))},
                  {QStringLiteral("text"), content->selection}},
                 callback);
        });
}

void AssistantSession::saveAnswer(const Answer& answer, const QString& title, SaveCallback callback) {
    QJsonArray sources;
    for (const SourceRef& source : answer.sources) {
        if (answer.citations.isEmpty() || answer.citations.contains(source.id))
            sources.append(source.toJson());
    }
    const bool report = answer.text.startsWith(QLatin1String("## What each source says"));
    save({{QStringLiteral("kind"), report ? QStringLiteral("research") : QStringLiteral("ai_response")},
          {QStringLiteral("title"), title.left(200)},
          {QStringLiteral("text"), answer.text},
          {QStringLiteral("sources"), sources}},
         std::move(callback));
}

void AssistantSession::importPdf(const QString& path, const QUrl& source, SaveCallback callback) {
    const QString key = addressKey(source);
    QString name = QFileInfo(source.path()).fileName();
    if (name.isEmpty()) name = QFileInfo(path).fileName();
    api_.uploadPdf(path, name, QUrl::fromEncoded(key.toUtf8()), settings_.ai().embeddingModel, this,
                   [this, key, callback = std::move(callback)](const Expected<QJsonDocument>& reply) {
                       if (const auto* error = std::get_if<ApiError>(&reply)) {
                           callback(error->message, false);
                           return;
                       }
                       const QJsonObject result = std::get<QJsonDocument>(reply).object();
                       const QJsonObject document = result.value(QStringLiteral("document")).toObject();
                       pdfDocuments_.insert(key, document.value(QStringLiteral("id")).toString());
                       QStringList message{
                           tr("Imported \"%1\", %2.")
                               .arg(document.value(QStringLiteral("title")).toString(),
                                    counted(document.value(QStringLiteral("page_count")).toInt(), "page"))};
                       const QJsonArray warnings = result.value(QStringLiteral("warnings")).toArray();
                       for (const QJsonValue& warning : warnings) message << warning.toString();
                       emit librarySaved();
                       callback(message.join(QLatin1Char(' ')), true);
                   });
}

void AssistantSession::importCurrentPdf(SaveCallback callback) {
    Tab* tab = tabs_.current();
    if (tab == nullptr) return;
    const QUrl url = tab->url();
    if (url.isLocalFile()) {
        importPdf(url.toLocalFile(), url, std::move(callback));
        return;
    }
    tabs_.context().downloads().fetchTemporary(
        tab->page(), url, this, [this, url, callback = std::move(callback)](const QString& path) {
            if (path.isEmpty()) {
                callback(tr("The PDF could not be downloaded."), false);
                return;
            }
            importPdf(path, url, callback);
        });
}

}  // namespace aura
