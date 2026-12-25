#pragma once

#include "aura/browser/BrowserContext.h"
#include "aura/browser/Workspace.h"
#include "aura/safety/SiteGuard.h"
#include "aura/settings/SettingsManager.h"
#include "aura/storage/Database.h"
#include "aura/storage/Stores.h"

#include <QEventLoop>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include "HttpServer.h"
#include <gtest/gtest.h>
#include <memory>

namespace aura::test {

/// Runs a real event loop until the condition holds. QTest::qWaitFor sleeps between rounds of events, which
/// slows Chromium down a hundredfold: a page that loads in 12 ms took 1.7 s.
/// Chromium gives up on a page process that does not answer after 15 s. The limit is longer, to see that.
inline bool waitUntil(const std::function<bool()>& condition, int ms = 30000) {
    if (condition()) return true;
    QEventLoop loop;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (condition()) loop.exit(1);
    });
    poll.start(1);
    QTimer::singleShot(ms, &loop, [&] { loop.exit(0); });
    return loop.exec() == 1;
}

/// The browser of one profile without its user interface, and a web server for it.
class BrowserTest : public testing::Test {
protected:
    explicit BrowserTest(bool persistent = false) : persistent_(persistent) { start(); }

    void start() {
        stores_ = std::make_unique<Stores>(dir_.filePath(QStringLiteral("browser.db")));
        BrowserSettings settings = stores_->settings.browser();
        settings.agentPrivateHosts = {site_.host()};
        settings.downloadDirectory = dir_.filePath(QStringLiteral("downloads"));
        stores_->settings.setBrowser(settings);
        context_ = std::make_unique<BrowserContext>(
            persistent_ ? dir_.path() : QString(),
            BrowserContext::Stores{stores_->history, stores_->bookmarks, stores_->downloads,
                                   stores_->settings, &guard_});
        workspace_ = std::make_unique<Workspace>(*context_, api_);
    }
    void stop() {
        workspace_.reset();
        context_.reset();
        stores_.reset();
    }

    TabManager& tabs() { return workspace_->tabs(); }
    QUrl page(const char* path) const { return site_.url(QString::fromLatin1(path)); }

    /// Opens a page and waits for it. The view gets a size, as layout decides what counts as visible.
    Tab* open(const QUrl& url) {
        Tab* tab = tabs().open(url);
        tab->view()->resize(1000, 700);
        tab->view()->show();
        EXPECT_TRUE(waitUntil([&] {
            return !tab->isLoading() && tab->progress() == 100 && tab->url() == url;
        })) << url.toString().toStdString()
            << " is at " << tab->url().toString().toStdString();
        return tab;
    }
    Tab* open(const char* path) { return open(page(path)); }

    QVariant evaluate(Tab* tab, const QString& script) {
        std::optional<QVariant> result;
        tab->page()->runJavaScript(script, [&](const QVariant& value) { result = value; });
        EXPECT_TRUE(waitUntil([&] { return result.has_value(); }));
        return result.value_or(QVariant());
    }

    std::optional<PageContent> read(Tab* tab) {
        std::optional<std::optional<PageContent>> result;
        tab->extractor().extract(tab, [&](const auto& content) { result = content; });
        EXPECT_TRUE(waitUntil([&] { return result.has_value(); }));
        return result.value_or(std::nullopt);
    }

    static QString textOf(const PageContent& page) {
        QStringList parts;
        for (const PageSection& section : page.sections) parts << section.heading << section.text;
        return parts.join(QLatin1Char('\n'));
    }

    struct Stores {
        explicit Stores(const QString& path)
            : db(path),
              history(db),
              bookmarks(db),
              session(db),
              downloads(db),
              values(db),
              settings(values) {}
        Database db;
        HistoryStore history;
        BookmarkStore bookmarks;
        SessionStore session;
        DownloadStore downloads;
        KeyValueStore values;
        SettingsManager settings;
    };

    bool persistent_;
    QTemporaryDir dir_;
    HttpServer site_;
    SiteGuard guard_{dir_.filePath(QStringLiteral("safety"))};
    ApiClient api_;
    std::unique_ptr<Stores> stores_;
    std::unique_ptr<BrowserContext> context_;
    std::unique_ptr<Workspace> workspace_;
};

}  // namespace aura::test
