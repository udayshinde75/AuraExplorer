#include "aura/browser/DownloadManager.h"

#include "aura/browser/BrowserContext.h"
#include "aura/common/Log.h"
#include "aura/safety/SiteGuard.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUuid>
#include <QWebEngineDownloadRequest>
#include <QWebEnginePage>

namespace aura {

DownloadManager::DownloadManager(BrowserContext& context) : context_(context) {
    connect(context.profile(), &QWebEngineProfile::downloadRequested, this, &DownloadManager::accept);
    connect(context.agentProfile(), &QWebEngineProfile::downloadRequested, this,
            [](QWebEngineDownloadRequest* request) {
                qCInfo(lcBrowser) << "blocked a download on an agent page";
                request->cancel();
            });
}

DownloadManager::~DownloadManager() = default;

QString DownloadManager::freeFileName(const QString& directory, const QString& name) {
    static const QRegularExpression unsafe(
        QStringLiteral("[\\x00-\\x1f\\x7f/\\\\:*?\"<>|\\x{202a}-\\x{202e}\\x{2066}-\\x{2069}]"));
    QString safe = QString(name).replace(unsafe, QStringLiteral("_")).trimmed().right(180);
    while (safe.startsWith(QLatin1Char('.'))) safe.remove(0, 1);  // no hidden files, no ".."
    if (safe.isEmpty()) safe = QStringLiteral("download");
    const QFileInfo info(safe);
    const QString suffix = info.suffix().isEmpty() ? QString() : QLatin1Char('.') + info.suffix();
    QString candidate = safe;
    for (int n = 1; QFileInfo::exists(QDir(directory).filePath(candidate)); ++n) {
        candidate = QStringLiteral("%1 (%2)%3").arg(info.completeBaseName()).arg(n).arg(suffix);
    }
    return candidate;
}

void DownloadManager::fetchTemporary(QWebEnginePage* page, const QUrl& url, QObject* context,
                                     std::function<void(QString)> callback) {
    const QString key = QStringLiteral("aura-%1.pdf").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    if (!temporary_.isValid()) {
        callback({});
        return;
    }
    fetches_.insert(key, {context, std::move(callback)});
    page->download(url, key);
}

void DownloadManager::accept(QWebEngineDownloadRequest* request) {
    if (fetches_.contains(request->suggestedFileName())) {
        const Fetch target = fetches_.take(request->suggestedFileName());
        const QString path = temporary_.filePath(request->suggestedFileName());
        request->setDownloadDirectory(temporary_.path());
        request->setDownloadFileName(QFileInfo(path).fileName());
        connect(request, &QWebEngineDownloadRequest::isFinishedChanged, this, [request, target, path] {
            if (!request->isFinished() || !target.context) return;
            target.callback(request->state() == QWebEngineDownloadRequest::DownloadCompleted ? path
                                                                                             : QString());
        });
        request->accept();
        return;
    }

    if (const SiteGuard* guard = context_.stores().siteGuard;
        guard != nullptr && guard->check(request->url())) {
        qCInfo(lcSafety) << "stopped a download from a dangerous site";
        request->cancel();
        emit refused(request->url().host());
        return;
    }

    QString directory = context_.stores().settings.browser().downloadDirectory;
    if (directory.isEmpty()) directory = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    QDir().mkpath(directory);
    const QString name = freeFileName(directory, request->suggestedFileName());
    request->setDownloadDirectory(directory);
    request->setDownloadFileName(name);
    const QString path = QDir(directory).filePath(name);
    // A private window saves the file the user asked for, but keeps no record of it.
    const qint64 id =
        context_.isPrivate() ? -(++counter_) : context_.stores().downloads.add(request->url(), path);
    active_.append({id, request});

    connect(request, &QWebEngineDownloadRequest::receivedBytesChanged, this, &DownloadManager::changed);
    connect(request, &QWebEngineDownloadRequest::isFinishedChanged, this, [this, request, id, path] {
        if (!request->isFinished()) return;
        const bool ok = request->state() == QWebEngineDownloadRequest::DownloadCompleted;
        const bool cancelled = request->state() == QWebEngineDownloadRequest::DownloadCancelled;
        if (id > 0) {
            const QString state = ok          ? QStringLiteral("completed")
                                  : cancelled ? QStringLiteral("cancelled")
                                              : QStringLiteral("interrupted");
            context_.stores().downloads.update(id, state, request->receivedBytes());
        }
        active_.removeIf([id](const ActiveDownload& entry) { return entry.recordId == id; });
        emit finished(path, ok);
        emit changed();
    });
    request->accept();
    emit started(name);
    emit changed();
}

void DownloadManager::cancel(qint64 recordId) {
    for (const ActiveDownload& entry : std::as_const(active_)) {
        if (entry.recordId == recordId && entry.request) {
            entry.request->cancel();
            return;
        }
    }
}

}  // namespace aura
