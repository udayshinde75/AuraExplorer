#pragma once

#include "aura/settings/SettingsManager.h"
#include "aura/storage/Stores.h"

#include <QObject>
#include <QString>
#include <QWebEngineProfile>

#include <memory>

namespace aura {

class DownloadManager;
class SiteGuard;

/// The web-facing state shared by the tabs of a window: cookies, cache, scripts, and where visits are
/// recorded.
///
/// There are two web profiles. Pages the agent opens use `agentProfile`, which never touches the disk and
/// does not contain the user's logins, so nothing the agent is tricked into can act in the user's name.
class BrowserContext : public QObject {
    Q_OBJECT
public:
    struct Stores {
        HistoryStore& history;
        BookmarkStore& bookmarks;
        DownloadStore& downloads;
        SettingsManager& settings;
        SiteGuard* siteGuard = nullptr;  // none: sites are not checked
    };

    /// `storageDir` is empty for a private window: nothing it does is written to disk.
    BrowserContext(const QString& storageDir, Stores stores, QObject* parent = nullptr);
    ~BrowserContext() override;

    bool isPrivate() const { return profile_->isOffTheRecord(); }
    QWebEngineProfile* profile() const { return profile_.get(); }
    QWebEngineProfile* agentProfile() const { return agentProfile_.get(); }
    DownloadManager& downloads() const { return *downloadManager_; }
    const Stores& stores() const { return stores_; }

    /// Cookies, site storage and cache. Not the library or history.
    void clearSiteData();

private:
    void applySettings();

    Stores stores_;
    std::unique_ptr<QWebEngineProfile> profile_;
    std::unique_ptr<QWebEngineProfile> agentProfile_;
    std::unique_ptr<DownloadManager> downloadManager_;
};

}  // namespace aura
