#include "aura/common/Text.h"
#include "aura/common/UrlUtils.h"

#include <gtest/gtest.h>

using namespace aura;

namespace {

const QString kSearch = QStringLiteral("https://search.example/?q=%1");

struct Input {
    const char* typed;
    const char* expected;
};

class UserInput : public testing::TestWithParam<Input> {};

TEST_P(UserInput, BecomesAnAddressOrASearch) {
    EXPECT_EQ(url::fromUserInput(QString::fromUtf8(GetParam().typed), kSearch).toEncoded().toStdString(),
              GetParam().expected);
}

INSTANTIATE_TEST_SUITE_P(
    Url, UserInput,
    testing::Values(Input{"example.com", "https://example.com"},
                    Input{"  example.com/a?b=c  ", "https://example.com/a?b=c"},
                    Input{"http://example.com", "http://example.com"},
                    Input{"localhost:3000/x", "http://localhost:3000/x"},
                    Input{"192.168.1.1", "http://192.168.1.1"}, Input{"[::1]:8080", "http://[::1]:8080"},
                    Input{"file:///tmp/a.pdf", "file:///tmp/a.pdf"}, Input{"about:blank", "about:blank"},
                    Input{"what is raii", "https://search.example/?q=what%20is%20raii"},
                    Input{"main.cpp", "https://search.example/?q=main.cpp"},
                    Input{"a&b #1 100%", "https://search.example/?q=a%26b%20%231%20100%25"},
                    Input{"std::vector", "https://search.example/?q=std%3A%3Avector"},
                    Input{"3.14", "https://search.example/?q=3.14"}, Input{"", ""}));

TEST(Url, ScriptsTypedIntoTheAddressBarAreNeverRun) {
    for (const char* text :
         {"javascript:alert(1)", "JavaScript:alert(1)", " javascript:alert(1)", "data:text/html,<b>x",
          "vbscript:x", "qrc:/html/start.html", "chrome://settings", "blob:https://a/b"}) {
        const QUrl result = url::fromUserInput(QString::fromUtf8(text), kSearch);
        EXPECT_EQ(result.host(), QStringLiteral("search.example")) << text;
    }
}

TEST(Url, PrivateHostsAreRecognisedInEverySpelling) {
    for (const char* host : {"localhost",       "LOCALHOST",
                             "app.localhost",   "127.0.0.1",
                             "127.1",           "0x7f000001",
                             "2130706433",      "0177.0.0.1",
                             "0.0.0.0",         "10.1.2.3",
                             "172.16.0.1",      "172.31.255.255",
                             "192.168.0.1",     "169.254.169.254",
                             "100.64.1.1",      "::1",
                             "[::1]",           "::ffff:10.0.0.1",
                             "::ffff:7f00:1",   "fe80::1",
                             "fd00::1",         "::",
                             "printer",         "nas.local",
                             "x.internal",      "router.lan",
                             "localhost.",      "224.0.0.1",
                             "255.255.255.255", ""}) {
        EXPECT_TRUE(url::isPrivateHost(QString::fromLatin1(host))) << host;
    }
    for (const char* host : {"example.com", "8.8.8.8", "172.32.0.1", "11.0.0.1", "2606:4700::1111",
                             "localhost.example.com", "local.example"}) {
        EXPECT_FALSE(url::isPrivateHost(QString::fromLatin1(host))) << host;
    }
}

TEST(Url, HostSpellingsSurviveQUrlNormalisation) {
    // What the policy sees is QUrl::host(), so test the whole path a hostile link takes.
    for (const char* address :
         {"http://0x7f.1/", "http://2130706433/", "http://127.1:8080/", "http://[::ffff:127.0.0.1]/",
          "http://LocalHost/", "http://127.0.0.1./", "http://%6c%6f%63%61%6c%68%6f%73%74/"}) {
        EXPECT_TRUE(url::isPrivateHost(QUrl(QString::fromLatin1(address)).host())) << address;
    }
}

TEST(Url, PrivateContentIsLocalFilesAndPrivateHosts) {
    EXPECT_TRUE(url::isPrivateContent(QUrl(QStringLiteral("file:///home/me/tax.pdf"))));
    EXPECT_TRUE(url::isPrivateContent(QUrl(QStringLiteral("http://192.168.1.20/wiki"))));
    EXPECT_FALSE(url::isPrivateContent(QUrl(QStringLiteral("https://example.com/"))));
}

}  // namespace

TEST(Text, LongAddressesGetPlacesToBreak) {
    const QString address = QStringLiteral("https://a.example/path?q=") +
                            QStringLiteral("ia=web&").repeated(50) + QString(100, QLatin1Char('x'));
    const QString result = breakable(address);
    EXPECT_EQ(QString(result).remove(QChar(0x200B)), address);
    for (const QString& part : result.split(QChar(0x200B))) EXPECT_LE(part.size(), 40);
    EXPECT_EQ(breakable(QStringLiteral("Read the page")), QStringLiteral("Read the page"));
}
