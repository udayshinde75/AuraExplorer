#include "aura/browser/BrowserController.h"
#include "aura/browser/DownloadManager.h"
#include "aura/common/UrlUtils.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QSignalSpy>

#include "BrowserEnv.h"

using namespace aura;
using namespace aura::test;
using AgentPolicy::Verdict;

namespace {

/// "evil.localhost" is a listed site that really answers, so a leak would show up in its requests.
class Warning : public BrowserTest {
protected:
    Warning() {
        QByteArray phishing;
        for (int i = 0; i < 600; ++i) phishing += "0.0.0.0 filler" + QByteArray::number(i) + ".example\n";
        store("phishing-filter-hosts.txt", phishing + "0.0.0.0 evil.localhost\n");
        store("urlhaus-filter-hosts-online.txt", phishing.left(2000));
        guard_.setSource({});
        guard_.start();
        site_.on(QStringLiteral("/trap"), [](const Request&) {
            return Response::html("<title>Trap</title><p>Type your password.</p>");
        });
    }
    void store(const char* name, const QByteArray& text) {
        const QDir folder(dir_.filePath(QStringLiteral("safety")));
        ASSERT_TRUE(folder.mkpath(QStringLiteral(".")));
        QFile file(folder.filePath(QString::fromLatin1(name)));
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(text);
    }
    QUrl evil(const char* path = "/trap") const {
        QUrl url = page(path);
        url.setHost(QStringLiteral("evil.localhost"));
        return url;
    }
    void serve(const char* path, const QByteArray& html) {
        site_.on(QString::fromLatin1(path), [html](const Request&) { return Response::html(html); });
    }
    static bool warned(Tab* tab) {
        return waitUntil([&] {
            return !url::blockedAddress(tab->url()).isEmpty() && !tab->isLoading() &&
                   tab->title() == QStringLiteral("Dangerous site blocked");
        });
    }
    bool untouched() const { return site_.count(QStringLiteral("/trap")) == 0; }
};

TEST_F(Warning, ADangerousSiteIsNotContactedAndTheWarningNamesIt) {
    Tab* tab = tabs().open(evil());
    ASSERT_TRUE(warned(tab));
    EXPECT_TRUE(untouched());
    EXPECT_EQ(url::blockedAddress(tab->url()), evil());
    EXPECT_EQ(evaluate(tab, QStringLiteral("document.getElementById('site').textContent")).toString(),
              evil().authority());
    EXPECT_TRUE(stores_->history.search(QStringLiteral("evil"), 5).isEmpty());
    EXPECT_FALSE(read(tab)) << "the assistant does not read the warning";
}

TEST_F(Warning, GoBackReturnsToThePageBefore) {
    Tab* tab = open("/memory/raii.html");
    tab->load(evil());
    ASSERT_TRUE(warned(tab));
    evaluate(tab, QStringLiteral("document.getElementById('back').click()"));
    EXPECT_TRUE(waitUntil([&] { return tab->url() == page("/memory/raii.html") && !tab->isLoading(); }));

    Tab* fresh = tabs().open(evil());
    ASSERT_TRUE(warned(fresh));
    evaluate(fresh, QStringLiteral("document.getElementById('back').click()"));
    EXPECT_TRUE(waitUntil([&] { return fresh->url() == url::startPage(); })) << "nothing to go back to";
    EXPECT_TRUE(untouched());
}

TEST_F(Warning, OpenAnywayOpensThatSiteAndNoOther) {
    Tab* tab = tabs().open(evil());
    ASSERT_TRUE(warned(tab));
    evaluate(tab, QStringLiteral("document.getElementById('open').click()"));
    EXPECT_TRUE(waitUntil([&] { return tab->title() == QStringLiteral("Trap"); }));
    Tab* second = tabs().open(evil());
    EXPECT_TRUE(waitUntil([&] { return second->title() == QStringLiteral("Trap"); }))
        << "asked once is enough";
    Tab* other = tabs().open(QUrl(QStringLiteral("https://dangerous.invalid/")));
    EXPECT_TRUE(warned(other));
}

TEST_F(Warning, LinksRedirectsAndScriptsAreStoppedToo) {
    const QByteArray address = evil().toEncoded();
    site_.on(QStringLiteral("/redirect"), [address](const Request&) { return Response::redirect(address); });
    serve("/script", "<title>s</title><script>location.href='" + address + "'</script>");
    serve("/link", "<title>l</title><a id=a href='" + address + "'>Your bank</a>");
    EXPECT_TRUE(warned(tabs().open(page("/redirect"))));
    EXPECT_TRUE(warned(tabs().open(page("/script"))));
    Tab* tab = open("/link");
    evaluate(tab, QStringLiteral("document.getElementById('a').click()"));
    EXPECT_TRUE(warned(tab));
    EXPECT_TRUE(untouched());
}

TEST_F(Warning, ADangerousFrameStaysEmptyWhileThePageWorks) {
    serve("/frame", "<title>Frame</title><p>Fine</p><iframe src='" + evil().toEncoded() + "'></iframe>");
    Tab* tab = open("/frame");
    EXPECT_FALSE(waitUntil([&] { return !untouched(); }, 500));
    EXPECT_EQ(tab->title(), QStringLiteral("Frame"));
}

TEST_F(Warning, AFileFromADangerousSiteIsRefused) {
    const QDir folder(dir_.filePath(QStringLiteral("saved")));
    BrowserSettings settings = stores_->settings.browser();
    settings.downloadDirectory = folder.path();
    stores_->settings.setBrowser(settings);
    DownloadManager& downloads = context_->downloads();
    QSignalSpy refused(&downloads, &DownloadManager::refused);
    QSignalSpy started(&downloads, &DownloadManager::started);
    Tab* tab = open("/memory/raii.html");
    tab->page()->download(evil());
    ASSERT_TRUE(waitUntil([&] { return !refused.isEmpty(); }));
    EXPECT_EQ(refused.at(0).at(0).toString(), QStringLiteral("evil.localhost"));
    EXPECT_TRUE(started.isEmpty());
    EXPECT_TRUE(folder.entryList(QDir::Files).isEmpty());
    EXPECT_TRUE(stores_->downloads.recent(5).isEmpty());
}

TEST_F(Warning, AWebPageCannotAllowASiteItself) {
    // It imitates the warning page, and tries to open the real one with an address of its choice.
    const QByteArray address = evil().toEncoded();
    serve("/html/warning.html", "<title>f</title><a id=open href='" + address + "'>Open anyway</a>");
    Tab* tab =
        tabs().open(QUrl(page("/html/warning.html").toString() + QStringLiteral("?kind=phishing&url=") +
                         QString::fromLatin1(QUrl::toPercentEncoding(evil().toString()))));
    ASSERT_TRUE(waitUntil([&] { return tab->title() == QStringLiteral("f") && !tab->isLoading(); }));
    evaluate(tab, QStringLiteral("document.getElementById('open').click()"));
    EXPECT_TRUE(warned(tab));

    serve("/jump", "<title>j</title><script>location.href='qrc:/html/warning.html?url=" +
                       address.toPercentEncoding() + "'</script>");
    Tab* jump = open("/jump");
    EXPECT_FALSE(waitUntil([&] { return url::isInternal(jump->url()); }, 400));
    EXPECT_TRUE(guard_.check(evil()));
    EXPECT_TRUE(untouched());
}

TEST_F(Warning, AHostileAddressIsOnlyText) {
    QUrl url = evil();
    url.setPath(QStringLiteral("/<img src=x onerror=document.title='owned'>"));
    url.setQuery(QStringLiteral("a=\"><script>document.title='owned'</script>"));
    Tab* tab = tabs().open(url);
    ASSERT_TRUE(warned(tab));
    EXPECT_EQ(evaluate(tab, QStringLiteral("document.querySelectorAll('img').length")).toInt(), 0);
    EXPECT_FALSE(waitUntil([&] { return tab->title() == QStringLiteral("owned"); }, 200));
}

TEST_F(Warning, TheAgentIsRefusedEvenAfterTheUserAllowedTheSite) {
    BrowserSettings settings = stores_->settings.browser();
    settings.agentPrivateHosts << evil().authority();
    stores_->settings.setBrowser(settings);
    guard_.allow(evil());
    BrowserController controller(tabs());
    controller.begin(nullptr);
    const auto judge = [&](const char* tool, const QJsonObject& arguments) {
        std::optional<BrowserTools::Inspection> result;
        controller.inspect(QString::fromLatin1(tool), arguments, [&](const auto& found) { result = found; });
        EXPECT_TRUE(waitUntil([&] { return result.has_value(); }));
        return result->judgement;
    };
    const auto run = [&](const char* tool, const QJsonObject& arguments) {
        std::optional<ToolResult> result;
        controller.execute(QString::fromLatin1(tool), arguments, {},
                           [&](const auto& answer) { result = answer; });
        EXPECT_TRUE(waitUntil([&] { return result.has_value(); }, 20000));
        return *result;
    };
    const QJsonObject target{{QStringLiteral("url"), evil().toString()}};
    EXPECT_EQ(judge("navigate", target).verdict, Verdict::Block);

    // The page itself refuses as well, for redirects that no inspection can see.
    site_.on(QStringLiteral("/redirect"),
             [address = evil().toEncoded()](const Request&) { return Response::redirect(address); });
    const ToolResult result = run("navigate", {{QStringLiteral("url"), page("/redirect").toString()}});
    EXPECT_FALSE(result.ok);
    EXPECT_TRUE(result.error.contains(QStringLiteral("dangerous"))) << result.error.toStdString();
    EXPECT_TRUE(untouched());
}

TEST_F(Warning, TheAgentCannotPressOpenAnywayInAHandedOverTab) {
    BrowserSettings settings = stores_->settings.browser();
    settings.agentPrivateHosts << evil().authority();
    stores_->settings.setBrowser(settings);
    Tab* tab = tabs().open(evil());
    tab->view()->resize(1000, 700);
    tab->view()->show();
    ASSERT_TRUE(warned(tab));
    BrowserController controller(tabs());
    controller.begin(tab);
    std::optional<ToolResult> links;
    controller.execute(QStringLiteral("extract_links"), {}, {}, [&](const auto& answer) { links = answer; });
    ASSERT_TRUE(waitUntil([&] { return links.has_value(); }));
    const QJsonArray found = links->data.value(QStringLiteral("links")).toArray();
    ASSERT_EQ(found.size(), 1) << "the link is there to be tried";
    std::optional<BrowserTools::Inspection> judged;
    controller.inspect(QStringLiteral("click"),
                       {{QStringLiteral("ref"), found[0].toObject().value(QStringLiteral("ref"))}},
                       [&](const auto& answer) { judged = answer; });
    ASSERT_TRUE(waitUntil([&] { return judged.has_value(); }));
    EXPECT_EQ(judged->judgement.verdict, Verdict::Block);
    EXPECT_TRUE(untouched());
}

TEST_F(Warning, TheSettingTurnsItOffAndOn) {
    BrowserSettings settings = stores_->settings.browser();
    settings.warnDangerousSites = false;
    stores_->settings.setBrowser(settings);
    Tab* tab = tabs().open(evil());
    EXPECT_TRUE(waitUntil([&] { return tab->title() == QStringLiteral("Trap"); }));
    settings.warnDangerousSites = true;
    stores_->settings.setBrowser(settings);
    EXPECT_TRUE(warned(tabs().open(evil())));
}

TEST_F(Warning, ARestoredSessionChecksTheSiteAgain) {
    ASSERT_TRUE(warned(tabs().open(evil())));
    tabs().persistTo(stores_->session);
    ASSERT_TRUE(waitUntil([&] { return !stores_->session.load().isEmpty(); }));
    EXPECT_EQ(stores_->session.load().first().url, evil()) << "the site, not the warning page";
    stop();
    start();
    ASSERT_TRUE(tabs().restore(stores_->session));
    EXPECT_TRUE(warned(tabs().current()));
    EXPECT_TRUE(untouched());
}

}  // namespace
