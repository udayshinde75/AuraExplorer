#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QTemporaryDir>
#include <QUrl>

#include <functional>

QT_BEGIN_NAMESPACE
class QWebEngineDownloadRequest;
class QWebEnginePage;
QT_END_NAMESPACE

namespace aura {

class BrowserContext;

struct ActiveDownload {
    qint64 recordId = 0;
    QPointer<QWebEngineDownloadRequest> request;
};

/// Saves files to the download folder and records them. Never opens anything by itself.
class DownloadManager : public QObject {
    Q_OBJECT
public:
    explicit DownloadManager(BrowserContext& context);
    ~DownloadManager() override;

    int activeCount() const { return int(active_.size()); }
    const QList<ActiveDownload>& active() const { return active_; }
    void cancel(qint64 recordId);

    /// Fetches what a tab shows, with that tab's cookies, into a temporary file that is deleted at exit.
    /// Calls back with an empty path on failure.
    void fetchTemporary(QWebEnginePage* page, const QUrl& url, QObject* context,
                        std::function<void(QString)> callback);

    /// `name` reduced to a safe file name that does not exist in `directory` yet.
    static QString freeFileName(const QString& directory, const QString& name);

signals:
    void started(const QString& fileName);
    void finished(const QString& path, bool ok);
    /// A dangerous site tried to hand over a file.
    void refused(const QString& host);
    void changed();

private:
    void accept(QWebEngineDownloadRequest* request);

    struct Fetch {
        QPointer<QObject> context;
        std::function<void(QString)> callback;
    };

    BrowserContext& context_;
    QList<ActiveDownload> active_;
    QHash<QString, Fetch> fetches_;
    QTemporaryDir temporary_;
    int counter_ = 0;
};

}  // namespace aura
