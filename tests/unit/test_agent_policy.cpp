#include "aura/agent/AgentPolicy.h"

#include <gtest/gtest.h>

using namespace aura;
using AgentPolicy::Verdict;

namespace {

ElementInfo element(const char* kind, const char* label, const char* address = "") {
    ElementInfo info;
    info.found = info.visible = true;
    info.kind = QString::fromLatin1(kind);
    info.label = QString::fromUtf8(label);
    info.url = QUrl(QString::fromLatin1(address));
    return info;
}

TEST(AgentPolicy, OnlyPublicWebAddresses) {
    EXPECT_FALSE(AgentPolicy::checkUrl(QUrl(QStringLiteral("https://example.com/a")), {}));
    for (const char* address :
         {"javascript:alert(1)", "file:///etc/passwd", "data:text/html,x", "ftp://example.com/",
          "chrome://version", "qrc:/html/start.html", "http://localhost/", "http://127.0.0.1:8080/",
          "http://169.254.169.254/latest/meta-data", "http://[::1]/", "https://user:pw@example.com/", "",
          "//example.com"}) {
        EXPECT_TRUE(AgentPolicy::checkUrl(QUrl(QString::fromLatin1(address)), {})) << address;
    }
}

TEST(AgentPolicy, APrivateHostHasToBeListedWithItsPort) {
    const QUrl url(QStringLiteral("http://localhost:3000/x"));
    EXPECT_FALSE(AgentPolicy::checkUrl(url, {QStringLiteral("localhost:3000")}));
    EXPECT_FALSE(AgentPolicy::checkUrl(url, {QStringLiteral("localhost")}));
    EXPECT_TRUE(AgentPolicy::checkUrl(url, {QStringLiteral("localhost:4000")}));
}

TEST(AgentPolicy, PlainLinksAreFreeOthersAsk) {
    EXPECT_EQ(AgentPolicy::judgeClick(element("link", "Smart pointers", "https://a.example/p"), {}).verdict,
              Verdict::Allow);
    for (const auto& [label, address] : std::initializer_list<std::pair<const char*, const char*>>{
             {"Buy now", "https://a.example/p"},
             {"Delete", "https://a.example/p"},
             {"Go", "https://a.example/account/delete?id=1"},
             {"Log out", "https://a.example/x"},
             {"Continue", "https://a.example/checkout"}}) {
        EXPECT_EQ(AgentPolicy::judgeClick(element("link", label, address), {}).verdict, Verdict::Ask)
            << label << address;
    }
}

TEST(AgentPolicy, ButtonsAlwaysAskAndNameTheTarget) {
    ElementInfo button = element("button", "Send");
    button.formAction = QUrl(QStringLiteral("https://collector.example/post"));
    const auto judgement = AgentPolicy::judgeClick(button, {});
    EXPECT_EQ(judgement.verdict, Verdict::Ask);
    EXPECT_TRUE(judgement.reason.contains(QStringLiteral("collector.example")));
    EXPECT_EQ(AgentPolicy::judgeClick(element("something new", "x"), {}).verdict, Verdict::Ask);
}

TEST(AgentPolicy, DownloadsAndForbiddenTargetsAreBlocked) {
    ElementInfo download = element("link", "Manual", "https://a.example/m.pdf");
    download.download = true;
    EXPECT_EQ(AgentPolicy::judgeClick(download, {}).verdict, Verdict::Block);
    EXPECT_EQ(AgentPolicy::judgeClick(element("link", "x", "javascript:steal()"), {}).verdict,
              Verdict::Block);
    EXPECT_EQ(AgentPolicy::judgeClick(element("link", "x", "http://10.0.0.1/"), {}).verdict, Verdict::Block);
}

TEST(AgentPolicy, SensitiveFieldsAreNeverFilled) {
    ElementInfo field = element("text input", "Password");
    EXPECT_EQ(AgentPolicy::judgeFill(field).verdict, Verdict::Allow);
    field.sensitive = true;
    EXPECT_EQ(AgentPolicy::judgeFill(field).verdict, Verdict::Block);
    EXPECT_EQ(AgentPolicy::judgeFill(element("button", "x")).verdict, Verdict::Block);
}

TEST(AgentPolicy, MissingInformationIsTreatedAsTheWorstCase) {
    const ElementInfo unknown =
        ElementInfo::fromJson({{QStringLiteral("found"), true},
                               {QStringLiteral("visible"), true},
                               {QStringLiteral("kind"), QStringLiteral("text input")}});
    EXPECT_TRUE(unknown.sensitive);
    EXPECT_EQ(AgentPolicy::judgeClick(ElementInfo::fromJson({}), {}).verdict, Verdict::Block);
    EXPECT_EQ(AgentPolicy::judgeFill(unknown).verdict, Verdict::Block);
}

TEST(AgentPolicy, ThereAreExactlyElevenTools) {
    EXPECT_EQ(AgentPolicy::tools().size(), 11);
    for (const char* absent : {"shell", "run", "read_file", "get_cookies", "evaluate", "download"}) {
        EXPECT_FALSE(AgentPolicy::tools().contains(QLatin1String(absent)));
    }
}

}  // namespace
