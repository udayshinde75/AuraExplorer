#include "aura/browser/DownloadManager.h"
#include "aura/common/UrlUtils.h"

#include <QFile>
#include <QSignalSpy>
#include <QWebEngineHistory>

#include "BrowserEnv.h"

using namespace aura;
using namespace aura::test;

namespace {

class Tabs : public BrowserTest {};

TEST_F(Tabs, APageLoadsWithTitleAndIsRemembered) {
    Tab* tab = open("/memory/raii.html");
    EXPECT_EQ(tab->title(), QStringLiteral("RAII: tying resources to object lifetime"));
    // This profile is private, so it must leave no trace.
    EXPECT_TRUE(stores_->history.search({}).isEmpty());
}

TEST_F(Tabs, BackAndForward) {
    Tab* tab = open("/memory/raii.html");
    auto& navigation = workspace_->navigation();
    EXPECT_FALSE(navigation.state().canGoBack);
    navigation.go(page("/memory/index.html").toString());
    ASSERT_TRUE(waitUntil(
        [&] { return tab->title() == QStringLiteral("Memory management articles") && !tab->isLoading(); }));
    ASSERT_TRUE(navigation.state().canGoBack);
    navigation.back();
    ASSERT_TRUE(waitUntil([&] { return tab->url() == page("/memory/raii.html") && !tab->isLoading(); }));
    EXPECT_TRUE(navigation.state().canGoForward);
    navigation.forward();
    EXPECT_TRUE(waitUntil([&] { return tab->url() == page("/memory/index.html"); }));
}

TEST_F(Tabs, ReloadFetchesAgain) {
    int version = 0;
    site_.on(QStringLiteral("/n"), [&](const Request&) {
        return Response::html("<title>v" + QByteArray::number(++version) + "</title>");
    });
    Tab* tab = open("/n");
    EXPECT_EQ(tab->title(), QStringLiteral("v1"));
    workspace_->navigation().reload();
    EXPECT_TRUE(waitUntil([&] { return tab->title() == QStringLiteral("v2"); }));
}

TEST_F(Tabs, StopEndsASlowLoad) {
    site_.on(QStringLiteral("/slow"), [](const Request&) {
        Response response = Response::html("<title>late</title>");
        response.delayMs = 20000;
        return response;
    });
    Tab* tab = tabs().open(page("/slow"));
    ASSERT_TRUE(waitUntil([&] { return tab->isLoading(); }));
    QTest::qWait(200);
    workspace_->navigation().stop();
    EXPECT_TRUE(waitUntil([&] { return !tab->isLoading(); }, 5000));
}

TEST_F(Tabs, AFailedLoadIsReportedAndTheBrowserGoesOn) {
    Tab* tab = tabs().open(QUrl(QStringLiteral("http://127.0.0.1:9/")));
    QSignalSpy ended(tab, &Tab::loadEnded);
    ASSERT_TRUE(waitUntil([&] { return ended.count() > 0; }));
    EXPECT_FALSE(ended.at(0).at(0).toBool());
    tab->load(page("/memory/raii.html"));
    EXPECT_TRUE(waitUntil([&] { return tab->title().startsWith(QStringLiteral("RAII")); }));
}

TEST_F(Tabs, OrderAndCurrentTabStayRightWhenClosingAndMoving) {
    Tab* a = tabs().open(page("/a"));
    Tab* b = tabs().open(page("/b"));
    Tab* c = tabs().open(page("/c"));
    ASSERT_EQ(tabs().current(), c);
    tabs().move(2, 0);
    EXPECT_EQ(tabs().at(0), c);
    EXPECT_EQ(tabs().current(), c);
    tabs().activate(1);
    EXPECT_EQ(tabs().current(), a);
    tabs().close(0);
    EXPECT_EQ(tabs().current(), a);
    tabs().close(0);
    EXPECT_EQ(tabs().current(), b);
    QSignalSpy closed(&tabs(), &TabManager::allClosed);
    tabs().close(0);
    EXPECT_EQ(closed.count(), 1);
    EXPECT_EQ(tabs().current(), nullptr);
    tabs().close(0);  // nothing there
    EXPECT_EQ(closed.count(), 1);
}

TEST_F(Tabs, ADuplicateHasTheHistoryToo) {
    Tab* tab = open("/memory/index.html");
    tab->load(page("/memory/raii.html"));
    ASSERT_TRUE(
        waitUntil([&] { return tab->title().startsWith(QStringLiteral("RAII")) && !tab->isLoading(); }));
    Tab* copy = tabs().duplicate(0);
    ASSERT_TRUE(waitUntil([&] { return copy->title() == tab->title(); }));
    EXPECT_TRUE(copy->page()->history()->canGoBack());
    EXPECT_EQ(tabs().indexOf(copy), 1);
}

TEST_F(Tabs, AClosedTabCanBeReopened) {
    open("/memory/raii.html");
    tabs().open();
    tabs().close(0);
    ASSERT_TRUE(tabs().canReopen());
    tabs().reopenClosed();
    EXPECT_TRUE(waitUntil([&] { return tabs().current()->title().startsWith(QStringLiteral("RAII")); }));
}

TEST_F(Tabs, ALinkWithATargetOpensATabNextToItsOpener) {
    Tab* tab = open("/popup.html");
    tabs().open(page("/other"), true);
    // Chromium ignores input until a page has been painted once.
    evaluate(
        tab,
        QStringLiteral(
            "requestAnimationFrame(() => requestAnimationFrame(() => document.body.dataset.painted = 1));1"));
    ASSERT_TRUE(waitUntil([&] {
        return evaluate(tab, QStringLiteral("document.body.dataset.painted")).toString() ==
               QStringLiteral("1");
    }));
    QTest::mouseClick(tab->view()->focusProxy() != nullptr ? tab->view()->focusProxy() : tab->view(),
                      Qt::LeftButton, {}, QPoint(30, 15));
    ASSERT_TRUE(waitUntil([&] { return tabs().count() == 3; }));
    EXPECT_EQ(tabs().currentIndex(), 1);
    EXPECT_TRUE(waitUntil([&] { return tabs().current()->url() == page("/memory/raii.html"); }));
}

TEST_F(Tabs, WebPagesCannotOpenInternalPages) {
    site_.on(QStringLiteral("/evil"), [](const Request&) {
        return Response::html("<script>location='qrc:/html/start.html'</script>");
    });
    Tab* tab = tabs().open(page("/evil"));
    QTest::qWait(800);
    EXPECT_NE(tab->url(), url::startPage());
}

TEST_F(Tabs, TheStartPageListsBookmarksAsPlainText) {
    stores_->bookmarks.add(QUrl(QStringLiteral("https://a.example/")),
                           QStringLiteral("<img src=x onerror=document.title='pwned'>"));
    Tab* tab = tabs().open();
    ASSERT_TRUE(waitUntil([&] {
        return evaluate(tab, QStringLiteral("document.querySelectorAll('#bookmarks a').length")).toInt() == 1;
    }));
    EXPECT_EQ(evaluate(tab, QStringLiteral("document.querySelectorAll('#bookmarks img').length")).toInt(), 0);
    EXPECT_TRUE(evaluate(tab, QStringLiteral("document.querySelector('#bookmarks a').textContent"))
                    .toString()
                    .contains(QStringLiteral("<img")));
}

TEST_F(Tabs, ManyTabsLoadOnlyWhenShown) {
    QList<SessionTab> saved;
    for (int i = 0; i < 60; ++i)
        saved.append({page("/memory/raii.html"), QStringLiteral("Tab %1").arg(i), i == 30});
    stores_->session.save(saved);
    ASSERT_TRUE(tabs().restore(stores_->session));
    EXPECT_EQ(tabs().count(), 60);
    EXPECT_EQ(tabs().currentIndex(), 30);
    ASSERT_TRUE(waitUntil([&] {
        return !tabs().current()->isLoading() && tabs().current()->title().startsWith(QStringLiteral("RAII"));
    }));
    EXPECT_EQ(site_.count(QStringLiteral("/memory/raii.html")), 1);
    EXPECT_EQ(tabs().at(3)->title(), QStringLiteral("Tab 3"));
    tabs().activate(3);
    EXPECT_TRUE(waitUntil([&] { return site_.count(QStringLiteral("/memory/raii.html")) == 2; }));
}

TEST_F(Tabs, DownloadsAreSavedUnderASafeName) {
    site_.on(QStringLiteral("/file"), [](const Request&) {
        return Response{200,
                        {{"Content-Type", "application/octet-stream"},
                         {"Content-Disposition", "attachment; filename=\"report.bin\""}},
                        "12345"};
    });
    QSignalSpy finished(&context_->downloads(), &DownloadManager::finished);
    tabs().open(page("/file"));
    ASSERT_TRUE(waitUntil([&] { return finished.count() == 1; }));
    EXPECT_TRUE(finished.at(0).at(1).toBool());
    QFile file(dir_.filePath(QStringLiteral("downloads/report.bin")));
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_EQ(file.readAll(), "12345");
    EXPECT_TRUE(stores_->downloads.recent().isEmpty()) << "a private window keeps no list";
}

TEST(DownloadNames, CannotLeaveTheFolderOrHide) {
    const QTemporaryDir dir;
    EXPECT_EQ(DownloadManager::freeFileName(dir.path(), QStringLiteral("../../.bashrc")),
              QStringLiteral("_.._.bashrc"));
    EXPECT_EQ(DownloadManager::freeFileName(dir.path(), QStringLiteral("..")), QStringLiteral("download"));
    EXPECT_EQ(DownloadManager::freeFileName(dir.path(), QStringLiteral("a\nb\u202Efdp.exe")),
              QStringLiteral("a_b_fdp.exe"));
    ASSERT_TRUE(QFile(dir.filePath(QStringLiteral("a.tar.gz"))).open(QIODevice::WriteOnly));
    EXPECT_EQ(DownloadManager::freeFileName(dir.path(), QStringLiteral("a.tar.gz")),
              QStringLiteral("a.tar (1).gz"));
}

class PersistentTabs : public BrowserTest {
protected:
    PersistentTabs() : BrowserTest(true) {}
};

TEST_F(PersistentTabs, TabsHistoryAndCookiesSurviveARestart) {
    site_.on(QStringLiteral("/login"), [](const Request&) {
        Response response = Response::html("<title>in</title>");
        response.headers.emplace_back("Set-Cookie", "session=abc; Max-Age=3600; Path=/");
        return response;
    });
    tabs().persistTo(stores_->session);
    open("/login");
    open("/memory/raii.html");
    tabs().activate(0);
    tabs().saveSession();
    QTest::qWait(500);  // Chromium writes cookies in the background
    stop();
    start();

    ASSERT_TRUE(tabs().restore(stores_->session));
    ASSERT_EQ(tabs().count(), 2);
    EXPECT_EQ(tabs().currentIndex(), 0);
    EXPECT_EQ(tabs().at(1)->title(), QStringLiteral("RAII: tying resources to object lifetime"));
    EXPECT_EQ(stores_->history.search(QStringLiteral("RAII")).size(), 1);
    ASSERT_TRUE(waitUntil([&] { return site_.count(QStringLiteral("/login")) == 2; }));
    EXPECT_EQ(site_.requests().last().headers.value("cookie"), "session=abc");
}

TEST_F(PersistentTabs, ATabThatIsStillLoadingIsNotLost) {
    site_.on(QStringLiteral("/slow"), [](const Request&) {
        Response response = Response::html("<title>late</title>");
        response.delayMs = 20000;
        return response;
    });
    tabs().persistTo(stores_->session);
    tabs().open(page("/slow"));
    open("/memory/raii.html");
    tabs().saveSession();
    const QList<SessionTab> saved = stores_->session.load();
    ASSERT_EQ(saved.size(), 2);
    EXPECT_EQ(saved.at(0).url, page("/slow"));
    EXPECT_TRUE(saved.at(0).title.isEmpty()) << "it has none yet";

    tabs().close(0);
    ASSERT_TRUE(tabs().canReopen());
    tabs().reopenClosed();
    EXPECT_TRUE(waitUntil([&] { return site_.count(QStringLiteral("/slow")) == 2; }));
}

TEST_F(PersistentTabs, SiteDataCanBeDeleted) {
    site_.on(QStringLiteral("/login"), [](const Request&) {
        Response response = Response::html("<title>in</title>");
        response.headers.emplace_back("Set-Cookie", "session=abc; Max-Age=3600; Path=/");
        return response;
    });
    open("/login");
    context_->clearSiteData();
    QTest::qWait(300);
    site_.on(QStringLiteral("/again"), [](const Request&) { return Response::html("x"); });
    open("/again");
    EXPECT_FALSE(site_.requests().last().headers.contains("cookie"));
}

}  // namespace
