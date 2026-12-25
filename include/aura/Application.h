#pragma once

#include "aura/ai/ApiClient.h"
#include "aura/ai/BackendProcess.h"
#include "aura/ai/ProviderCatalog.h"
#include "aura/browser/BrowserContext.h"
#include "aura/safety/SiteGuard.h"
#include "aura/settings/SettingsManager.h"
#include "aura/storage/Database.h"
#include "aura/storage/Stores.h"

#include <QLockFile>
#include <QObject>

#include <memory>
#include <vector>

namespace aura {

class MainWindow;
class Workspace;

/// Owns everything that lives as long as the process, and the windows. One process serves one profile.
class Application : public QObject {
    Q_OBJECT
public:
    /// Throws DatabaseError if the profile's database cannot be opened.
    Application(QString profile, const QString& dataDir);
    ~Application() override;

    /// False if another AURA process already uses this profile.
    bool lock();
    void start(const QList<QUrl>& addresses);

    static QString profileDirectory(const QString& root, const QString& profile);
    /// Letters, digits, space, dash and underscore. The name becomes a directory.
    static bool isValidProfileName(const QString& name);

    MainWindow* window() const;
    Workspace* workspace() const;
    BackendProcess& backend() { return backend_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Window;

    void openWindow(bool isPrivate, const QList<QUrl>& addresses);
    void startBackend();
    void chooseProfile();
    void closed(const QObject* window);
    void remember(const Window& entry);

    QString profile_;
    QString dataDir_;
    QLockFile lockFile_;
    Database database_;
    HistoryStore history_;
    BookmarkStore bookmarks_;
    SessionStore session_;
    DownloadStore downloads_;
    KeyValueStore values_;
    SettingsManager settings_;
    SiteGuard guard_;
    ApiClient api_;
    BackendProcess backend_;
    ProviderCatalog catalog_;
    std::unique_ptr<BrowserContext> context_;
    std::vector<std::unique_ptr<Window>> windows_;
    QStringList backendHosts_;
};

}  // namespace aura
