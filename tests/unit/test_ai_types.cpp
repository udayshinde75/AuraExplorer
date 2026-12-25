#include "aura/ai/ApiTypes.h"
#include "aura/ai/PageContent.h"
#include "aura/ai/SseParser.h"
#include "aura/settings/SettingsManager.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <gtest/gtest.h>

using namespace aura;

namespace {

QJsonObject object(const char* text) {
    return QJsonDocument::fromJson(text).object();
}

TEST(Sse, EventsSurviveAnyCut) {
    const QByteArray stream = QByteArray(
        ": ping\n\nevent: token\ndata: {\"text\":\"Gr\xc3\xbc\xc3\x9f"
        "e\"}\n\nevent: status\r\ndata: a\r\ndata: b\r\n\r\ndata: last\n\n");
    for (qsizetype cut = 0; cut <= stream.size(); ++cut) {
        SseParser parser;
        QList<SseEvent> events = parser.feed(stream.left(cut));
        events += parser.feed(stream.mid(cut));
        ASSERT_EQ(events.size(), 3) << "cut at " << cut;
        EXPECT_EQ(events[0].name, "token");
        EXPECT_EQ(QString::fromUtf8(events[0].data), QStringLiteral("{\"text\":\"Grüße\"}"));
        EXPECT_EQ(events[1].data, "a\nb");
        EXPECT_EQ(events[2].data, "last");
    }
}

TEST(Sse, AnUnfinishedEventIsNotReported) {
    SseParser parser;
    EXPECT_TRUE(parser.feed("event: done\ndata: {\"text\":\"half").isEmpty());
}

TEST(Answer, ReadsWhatTheBackendSends) {
    const Answer answer =
        Answer::fromJson(object(R"({"text":"A [2]","conversation_id":"c1","provider":"ollama","model":"m",
        "off_device":false,"found":true,"sources":[{"id":2,"title":"Doc","url":"https://a.example/x.pdf","page":7,"excerpt":"text"}],
        "citations":[2],"weak_citations":[2],"warnings":["w"],"context":{"page_hash":"abc","tokens":12,"truncated":true,"coverage":0.5},
        "timings":{"first_token_ms":10.5,"total_ms":20}})"));
    EXPECT_EQ(answer.text, QStringLiteral("A [2]"));
    ASSERT_EQ(answer.sources.size(), 1);
    EXPECT_EQ(answer.sources[0].page, 7);
    EXPECT_EQ(answer.citations, QList<int>{2});
    EXPECT_EQ(answer.weakCitations, QList<int>{2});
    EXPECT_EQ(answer.pageHash, QStringLiteral("abc"));
    EXPECT_TRUE(answer.truncated);
    EXPECT_DOUBLE_EQ(answer.firstTokenMs, 10.5);
}

TEST(Answer, NonsenseBecomesEmptyInsteadOfCrashing) {
    const Answer answer = Answer::fromJson(
        object(R"({"text":5,"sources":"no","citations":{"a":1},"context":[],"timings":null})"));
    EXPECT_TRUE(answer.text.isEmpty());
    EXPECT_TRUE(answer.sources.isEmpty());
    EXPECT_TRUE(answer.citations.isEmpty());
}

TEST(ApiError, CarriesTheFallbackWithoutChoosingIt) {
    const ApiError error = ApiError::fromJson(
        object(R"({"code":"provider_unavailable","message":"Ollama is not running.","request_id":"r1",
        "details":{"fallback":{"provider":"openai","model":"gpt-x","requires_approval":true,"sends_data_off_device":true}}})"));
    ASSERT_TRUE(error.fallback.has_value());
    EXPECT_EQ(error.fallback->provider, QStringLiteral("openai"));
    EXPECT_TRUE(error.fallback->sendsDataOffDevice);
    EXPECT_FALSE(ApiError::fromJson(object(R"({"code":"x","message":"y"})")).fallback.has_value());
}

TEST(PageContent, RequestHasNoCredentialsOrFragment) {
    PageContent page;
    page.url = QUrl(QStringLiteral("https://me:secret@example.com/a?b=1#token=xyz"));
    page.title = QStringLiteral("T");
    page.sections = {{QStringLiteral("H"), 2, QStringLiteral("body")}};
    page.isPrivate = true;
    const QJsonObject json = page.toJson();
    EXPECT_EQ(json.value(QStringLiteral("url")).toString(), QStringLiteral("https://example.com/a?b=1"));
    EXPECT_TRUE(json.value(QStringLiteral("private")).toBool());
    const PageContent copy = PageContent::fromJson(json);
    ASSERT_EQ(copy.sections.size(), 1);
    EXPECT_EQ(copy.sections[0].heading, QStringLiteral("H"));
    EXPECT_EQ(copy.sections[0].level, 2);
}

TEST(AgentTurn, ActionAndPlanAreRead) {
    const AgentTurn turn = AgentTurn::fromJson(
        object(R"({"task_id":"t","status":"running","stage":"execute","goal":"g","warnings":["w"],
        "plan":[{"description":"Open","url":"https://a.example"}],"action":{"id":3,"step":1,"tool":"click","arguments":{"ref":"e4"},
        "reason":"because","requires_approval":true,"approval_reason":"asks"}})"));
    ASSERT_TRUE(turn.action.has_value());
    EXPECT_EQ(turn.action->arguments.value(QStringLiteral("ref")).toString(), QStringLiteral("e4"));
    EXPECT_TRUE(turn.action->requiresApproval);
    EXPECT_FALSE(turn.isFinished());
    EXPECT_EQ(turn.warnings, QStringList{QStringLiteral("w")});
    ASSERT_EQ(turn.plan.size(), 1);
}

TEST(AiSettings, HybridModeRoutesByTaskAndKeepsTheLibraryLocal) {
    AiSettings settings;
    EXPECT_EQ(settings.providerFor(QStringLiteral("agent")), QStringLiteral("ollama"));
    settings.mode = AiMode::Hybrid;
    EXPECT_EQ(settings.providerFor(QStringLiteral("chat")), QStringLiteral("ollama"));
    EXPECT_EQ(settings.providerFor(QStringLiteral("research")), QStringLiteral("openai"));
    settings.routing.insert(QStringLiteral("documents"), QStringLiteral("openai"));
    EXPECT_EQ(settings.providerFor(QStringLiteral("documents")), QStringLiteral("ollama"));
    settings.allowPrivateToCloud = true;
    EXPECT_EQ(settings.providerFor(QStringLiteral("documents")), QStringLiteral("openai"));
}

TEST(AiSettings, UnknownModeMeansThisDeviceOnly) {
    EXPECT_EQ(aiModeFromString(QStringLiteral("whatever")), AiMode::Local);
}

TEST(AiSettings, RequestNamesAnApprovedProviderOnlyWhenGiven) {
    const AiSettings settings;
    EXPECT_FALSE(settings.toJson().contains(QStringLiteral("provider")));
    EXPECT_EQ(settings.toJson(QStringLiteral("openai")).value(QStringLiteral("provider")).toString(),
              QStringLiteral("openai"));
    EXPECT_FALSE(settings.toJson().value(QStringLiteral("allow_private_to_cloud")).toBool());
}

}  // namespace
