#include "aura/common/UrlUtils.h"
#include "aura/safety/SiteGuard.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "HttpServer.h"
#include <gtest/gtest.h>

using namespace aura;
using test::HttpServer;
using test::Request;
using test::Response;
using Threat = SiteGuard::Threat;

namespace {

const QString kPhishing = QStringLiteral("/phishing-filter-hosts.txt");
const QString kMalware = QStringLiteral("/urlhaus-filter-hosts-online.txt");

/// A list in the publisher's format, long enough to be believed.
QByteArray listWith(const QByteArray& hosts, int filler) {
    QByteArray text = "# Title: Test list\n0.0.0.0 0.0.0.0\n" + hosts;
    for (int i = 0; i < filler; ++i) text += "0.0.0.0 filler" + QByteArray::number(i) + ".example\n";
    return text;
}

class Guard : public testing::Test {
protected:
    Guard() {
        serve(kPhishing, listWith("0.0.0.0 bank-login.example\n0.0.0.0 Dotted.Example.\n"
                                  "0.0.0.0 xn--pypal-4ve.example # look-alike\n0.0.0.0 both.example\n",
                                  600));
        serve(kMalware, listWith("0.0.0.0 files.host.example\n0.0.0.0 both.example\n", 50));
    }
    void serve(const QString& path, const QByteArray& body, int status = 200) {
        site_.on(path, [body, status](const Request&) {
            return Response{status, {{"Content-Type", "text/plain"}}, body};
        });
    }
    std::unique_ptr<SiteGuard> make() {
        auto guard = std::make_unique<SiteGuard>(dir_.filePath(QStringLiteral("safety")));
        guard->setSource(site_.url());
        return guard;
    }
    static bool ready(const SiteGuard& guard) {
        return QTest::qWaitFor([&] { return guard.updated().isValid(); }, 5000);
    }
    static QUrl web(const char* text) { return QUrl(QString::fromUtf8(text)); }

    QTemporaryDir dir_;
    HttpServer site_;
};

TEST_F(Guard, FindsListedSitesAndTheirSubdomainsOnly) {
    const auto guard = make();
    guard->start();
    ASSERT_TRUE(ready(*guard));
    EXPECT_EQ(guard->listed(web("https://bank-login.example/account?x=1")), Threat::Phishing);
    EXPECT_EQ(guard->listed(web("http://secure.www.BANK-login.example.:8080/")), Threat::Phishing);
    EXPECT_EQ(guard->listed(web("https://dotted.example/")), Threat::Phishing);
    EXPECT_EQ(guard->listed(web("https://files.host.example/a.dmg")), Threat::Malware);
    EXPECT_EQ(guard->listed(web("https://both.example/")), Threat::Malware)
        << "the more serious finding counts";
    EXPECT_EQ(guard->listed(web("https://pаypal.example/")), Threat::Phishing) << "with a Cyrillic letter";

    for (const char* harmless :
         {"https://notbank-login.example/", "https://bank-login.example.org/", "https://host.example/",
          "https://example/", "https://good.example/?u=https://bank-login.example/", "http://0.0.0.0/",
          "https://bank-login.example@good.example/", "qrc:/html/start.html", "file:///bank-login.example"}) {
        EXPECT_FALSE(guard->listed(web(harmless))) << harmless;
    }
}

TEST_F(Guard, AnAllowedSiteStaysAllowedButRemainsListed) {
    const auto guard = make();
    guard->start();
    ASSERT_TRUE(ready(*guard));
    guard->allow(web("https://www.bank-login.example/"));
    EXPECT_FALSE(guard->check(web("https://bank-login.example/other")));
    EXPECT_TRUE(guard->listed(web("https://bank-login.example/other"))) << "the agent is still refused";
    EXPECT_TRUE(guard->check(web("https://both.example/")));
}

TEST_F(Guard, ListsAreKeptAndNotFetchedAgainWhileTheyAreFresh) {
    {
        const auto guard = make();
        guard->start();
        ASSERT_TRUE(ready(*guard));
    }
    const auto again = make();
    again->start();
    EXPECT_TRUE(again->check(web("https://bank-login.example/"))) << "known before any download";
    QTest::qWait(150);
    EXPECT_EQ(site_.count(kPhishing), 1);
    EXPECT_EQ(site_.count(kMalware), 1);
}

TEST_F(Guard, AnOldListIsRenewed) {
    {
        const auto guard = make();
        guard->start();
        ASSERT_TRUE(ready(*guard));
    }
    QFile stored(dir_.filePath(QStringLiteral("safety") + kPhishing));
    ASSERT_TRUE(stored.open(QIODevice::ReadWrite));
    ASSERT_TRUE(
        stored.setFileTime(QDateTime::currentDateTime().addDays(-2), QFileDevice::FileModificationTime));
    stored.close();
    serve(kPhishing, listWith("0.0.0.0 brand-new.example\n", 600));
    const auto guard = make();
    guard->start();
    EXPECT_TRUE(QTest::qWaitFor([&] { return guard->check(web("https://brand-new.example/")).has_value(); }));
    EXPECT_FALSE(guard->check(web("https://bank-login.example/")))
        << "sites that were cleaned up are dropped";
    EXPECT_EQ(site_.count(kMalware), 1);
}

TEST_F(Guard, ABadAnswerNeverReplacesAGoodList) {
    {
        const auto guard = make();
        guard->start();
        ASSERT_TRUE(ready(*guard));
    }
    const QString path = dir_.filePath(QStringLiteral("safety") + kPhishing);
    const QByteArray html = "<html><body>Sign in to this Wi-Fi</body></html>";
    for (const auto& [body, status] : {std::pair<QByteArray, int>{html, 200},
                                       {QByteArray(), 200},
                                       {listWith("", 10), 200},
                                       {listWith("0.0.0.0 x.example\n", 900), 503}}) {
        QFile stored(path);
        ASSERT_TRUE(stored.open(QIODevice::ReadWrite));
        ASSERT_TRUE(
            stored.setFileTime(QDateTime::currentDateTime().addDays(-2), QFileDevice::FileModificationTime));
        stored.close();
        serve(kPhishing, body, status);
        const int before = site_.count(kPhishing);
        const auto guard = make();
        guard->start();
        ASSERT_TRUE(QTest::qWaitFor([&] { return site_.count(kPhishing) > before; }));
        QTest::qWait(80);
        EXPECT_TRUE(guard->check(web("https://bank-login.example/")))
            << status << body.left(20).toStdString();
        EXPECT_LT(guard->updated(), QDateTime::currentDateTime().addDays(-1)) << "and its age is not hidden";
    }
}

TEST_F(Guard, NothingIsFetchedWhenOffOrOverAnOpenConnection) {
    const auto off = make();
    off->setEnabled(false);
    off->start();
    QTest::qWait(100);
    EXPECT_TRUE(site_.requests().isEmpty());
    EXPECT_FALSE(off->listed(web("https://dangerous.invalid/")));
    off->setEnabled(true);
    EXPECT_TRUE(ready(*off)) << "turning it on fetches the lists";

    SiteGuard open(dir_.filePath(QStringLiteral("other")));
    open.setSource(web("http://lists.example.org/"));
    open.start();
    EXPECT_EQ(open.size(), 0);
    EXPECT_EQ(open.check(web("https://dangerous.invalid/")), Threat::Phishing)
        << "the test address needs no list";
}

TEST_F(Guard, TheRequestSaysNothingAboutTheUser) {
    const auto guard = make();
    guard->start();
    ASSERT_TRUE(ready(*guard));
    ASSERT_EQ(site_.requests().size(), 2);
    for (const Request& request : site_.requests()) {
        EXPECT_FALSE(request.headers.contains("cookie"));
        EXPECT_FALSE(request.headers.contains("referer"));
        EXPECT_TRUE(request.headers.value("user-agent").startsWith("AURA/"));
        EXPECT_FALSE(request.target.contains('?'));
    }
}

TEST(WarningPage, CarriesTheAddressUnchangedAndBelongsToNoOtherPage) {
    const QUrl blocked(QStringLiteral("https://user:secret@evil.example/a%20b?x=1&url=2+3%26#part"));
    const QUrl page = url::warningPage(blocked, QStringLiteral("phishing"));
    EXPECT_EQ(url::blockedAddress(page), blocked.adjusted(QUrl::RemoveUserInfo));
    EXPECT_FALSE(page.toString().contains(QStringLiteral("secret")));
    EXPECT_TRUE(url::forDisplay(page).startsWith(QStringLiteral("https://evil.example/")));
    EXPECT_TRUE(url::isInternal(page));
    EXPECT_TRUE(
        url::blockedAddress(QUrl(QStringLiteral("https://a.example/html/warning.html?url=https://b.example")))
            .isEmpty());
    EXPECT_TRUE(url::blockedAddress(QUrl(QStringLiteral("qrc:/html/warning.html?url=javascript:alert(1)")))
                    .isEmpty());
}

}  // namespace
