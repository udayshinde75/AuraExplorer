#include "aura/browser/BrowserContext.h"

#include "aura/browser/DownloadManager.h"
#include "aura/browser/PageScript.h"
#include "aura/safety/SiteGuard.h"

#include <QDir>
#include <QWebEngineCookieStore>
#include <QWebEngineSettings>

namespace aura {

namespace {

void configure(QWebEngineProfile& profile) {
    PageScript::install(profile);
    QWebEngineSettings& settings = *profile.settings();
    settings.setAttribute(QWebEngineSettings::PluginsEnabled, true);  // the built-in PDF viewer
    settings.setAttribute(QWebEngineSettings::PdfViewerEnabled, true);
    settings.setAttribute(QWebEngineSettings::FullScreenSupportEnabled, true);
    settings.setAttribute(QWebEngineSettings::ScrollAnimatorEnabled, true);
    settings.setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, false);
    settings.setAttribute(QWebEngineSettings::JavascriptCanAccessClipboard, false);
    settings.setAttribute(QWebEngineSettings::DnsPrefetchEnabled, false);
}

}  // namespace

BrowserContext::BrowserContext(const QString& storageDir, Stores stores, QObject* parent)
    : QObject(parent), stores_(stores) {
    if (storageDir.isEmpty()) {
        profile_ = std::make_unique<QWebEngineProfile>();
    } else {
        profile_ = std::make_unique<QWebEngineProfile>(QStringLiteral("aura"));
        profile_->setPersistentStoragePath(QDir(storageDir).filePath(QStringLiteral("web")));
        profile_->setCachePath(QDir(storageDir).filePath(QStringLiteral("cache")));
        profile_->setPersistentCookiesPolicy(QWebEngineProfile::AllowPersistentCookies);
    }
    agentProfile_ = std::make_unique<QWebEngineProfile>();
    configure(*profile_);
    configure(*agentProfile_);
    downloadManager_ = std::make_unique<DownloadManager>(*this);
    connect(&stores_.settings, &SettingsManager::browserChanged, this, &BrowserContext::applySettings);
    applySettings();
}

BrowserContext::~BrowserContext() = default;

void BrowserContext::applySettings() {
    if (stores_.siteGuard != nullptr)
        stores_.siteGuard->setEnabled(stores_.settings.browser().warnDangerousSites);
    const bool scripts = stores_.settings.browser().javascriptEnabled;
    for (QWebEngineProfile* profile : {profile_.get(), agentProfile_.get()}) {
        profile->settings()->setAttribute(QWebEngineSettings::JavascriptEnabled, scripts);
    }
}

void BrowserContext::clearSiteData() {
    profile_->cookieStore()->deleteAllCookies();
    profile_->clearHttpCache();
    profile_->clearAllVisitedLinks();
}

}  // namespace aura
