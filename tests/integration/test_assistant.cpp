#include "BackendEnv.h"

using namespace aura;
using namespace aura::test;
using Scope = AssistantSession::Scope;

namespace {

class Assistant : public BackendTest {};

TEST_F(Assistant, AnswersAboutThePageWithStreamingAndCitations) {
    open("/memory/raii.html");
    const Outcome outcome = ask("When is the resource released?");
    ASSERT_TRUE(outcome.answer) << outcome.error->message.toStdString();
    EXPECT_FALSE(outcome.streamed.isEmpty());
    EXPECT_FALSE(outcome.answer->offDevice);
    ASSERT_FALSE(outcome.answer->citations.isEmpty());
    EXPECT_TRUE(outcome.answer->sources.first().url.endsWith(QStringLiteral("/memory/raii.html")));
    EXPECT_FALSE(outcome.answer->text.contains(QStringLiteral("[99]")))
        << "an invented citation must be removed";
    const QByteArray sent = QJsonDocument(modelRequests()).toJson();
    EXPECT_TRUE(sent.contains("early returns and exceptions"));
    EXPECT_FALSE(sent.contains("<article>"));
}

TEST_F(Assistant, AFollowUpKeepsTheConversationAndSendsThePageOnce) {
    open("/memory/raii.html");
    ASSERT_TRUE(ask("What is RAII?").answer);
    const QString conversation = assistant().conversationId();
    ASSERT_FALSE(conversation.isEmpty());
    ASSERT_TRUE(ask("And the second point?").answer);
    EXPECT_EQ(assistant().conversationId(), conversation);
    const QJsonObject saved = get(QStringLiteral("conversations/") + conversation).object();
    EXPECT_EQ(saved.value(QStringLiteral("messages")).toArray().size(), 4);
}

TEST_F(Assistant, ARestartedBackendGetsThePageAgainWithoutTheUserNoticing) {
    open("/memory/raii.html");
    ASSERT_TRUE(ask("What is RAII?").answer);
    startBackend();
    const Outcome outcome = ask("Does it need a garbage collector?");
    ASSERT_TRUE(outcome.answer) << outcome.error->message.toStdString();
    EXPECT_FALSE(outcome.answer->sources.isEmpty());
    // This is a private window, whose conversation was only in the memory of the old process.
    EXPECT_TRUE(outcome.answer->warnings.last().contains(QStringLiteral("no longer available")));
}

TEST_F(Assistant, SummariesAndSelections) {
    Tab* tab = open("/memory/smart-pointers.html");
    EXPECT_TRUE(
        ask([&] { assistant().summarize(QStringLiteral("key_points"), QStringLiteral("k")); }).answer);
    const Outcome nothing =
        ask([&] { assistant().summarize(QStringLiteral("explain"), QStringLiteral("e"), true); });
    ASSERT_TRUE(nothing.error);
    EXPECT_EQ(nothing.error->code, QStringLiteral("no_selection"));
    evaluate(
        tab,
        QStringLiteral(
            "getSelection().selectAllChildren(document.querySelectorAll('h2')[2].nextElementSibling);1"));
    const Outcome explained =
        ask([&] { assistant().summarize(QStringLiteral("explain"), QStringLiteral("e"), true); });
    ASSERT_TRUE(explained.answer);
    EXPECT_TRUE(explained.answer->sources.first().excerpt.contains(QStringLiteral("break reference cycles")));
}

TEST_F(Assistant, GeneralQuestionsSendNoPage) {
    open("/memory/raii.html");
    assistant().setScope(Scope::General);
    ASSERT_TRUE(ask("Hello").answer);
    EXPECT_FALSE(QJsonDocument(modelRequests()).toJson().contains("RAII"));
}

TEST_F(Assistant, ComparesOnlyTheChosenTabs) {
    Tab* a = open("/memory/raii.html");
    Tab* b = open("/memory/smart-pointers.html");
    open("/injection.html");
    const Outcome outcome =
        ask([&] { assistant().compare({a->id(), b->id()}, QStringLiteral("ownership")); });
    ASSERT_TRUE(outcome.answer) << outcome.error->message.toStdString();
    ASSERT_EQ(outcome.answer->sources.size(), 2);
    EXPECT_EQ(outcome.answer->citations, (QList<int>{1, 2}));
    EXPECT_FALSE(QJsonDocument(modelRequests()).toJson().contains("watering"));
}

TEST_F(Assistant, ATabThatWasNotLoadedYetIsLoadedForResearch) {
    Tab* a = open("/memory/raii.html");
    Tab* b = tabs().open(page("/memory/garbage-collection.html"), true);
    b->setPending(page("/memory/smart-pointers.html"), QStringLiteral("later"));
    const Outcome outcome =
        ask([&] { assistant().research({a->id(), b->id()}, QStringLiteral("Who owns the object?")); });
    ASSERT_TRUE(outcome.answer) << outcome.error->message.toStdString();
    EXPECT_EQ(outcome.answer->sources.size(), 2);
}

TEST_F(Assistant, StopEndsTheAnswerAndTheModelsWork) {
    setAi([](AiSettings& ai) { ai.localModel = QStringLiteral("test-slow"); });
    open("/memory/raii.html");
    bool started = false;
    QObject::connect(&assistant(), &AssistantSession::tokenReceived, &api_, [&] { started = true; });
    assistant().ask(QStringLiteral("Tell me everything"));
    ASSERT_TRUE(waitUntil([&] { return started; }));
    assistant().stop();
    EXPECT_FALSE(assistant().isBusy());
    // The backend notices the closed connection and saves what there is as incomplete.
    const QString id = assistant().conversationId();
    ASSERT_TRUE(waitUntil([&] {
        const QJsonArray messages =
            get(QStringLiteral("conversations/") + id).object().value(QStringLiteral("messages")).toArray();
        return messages.size() == 2 &&
               messages.last().toObject().value(QStringLiteral("status")).toString() !=
                   QStringLiteral("complete");
    }));
}

TEST_F(Assistant, WhenOllamaIsDownACloudFallbackIsOfferedNotTaken) {
    setAi([](AiSettings& ai) {
        ai.mode = AiMode::Hybrid;
        ai.localModel = QStringLiteral("test-fail");
    });
    assistant().setScope(Scope::General);
    const Outcome failed = ask("Hello");
    ASSERT_TRUE(failed.error);
    ASSERT_TRUE(failed.error->fallback);
    EXPECT_EQ(failed.error->fallback->provider, QStringLiteral("openai"));
    for (const QJsonValue& request : modelRequests()) {
        EXPECT_NE(request.toObject().value(QStringLiteral("path")).toString(),
                  QStringLiteral("/v1/chat/completions"));
    }
    const Outcome retried = ask([&] { assistant().retryWith(QStringLiteral("openai")); });
    ASSERT_TRUE(retried.answer) << retried.error->message.toStdString();
    EXPECT_TRUE(retried.answer->offDevice);
}

TEST_F(Assistant, InLocalModeNoCloudFallbackIsOffered) {
    setAi([](AiSettings& ai) { ai.localModel = QStringLiteral("test-fail"); });
    assistant().setScope(Scope::General);
    const Outcome failed = ask("Hello");
    ASSERT_TRUE(failed.error);
    EXPECT_FALSE(failed.error->fallback);
}

TEST_F(Assistant, PrivateContentNeedsConsentForTheCloud) {
    setAi([](AiSettings& ai) { ai.mode = AiMode::Cloud; });
    open("/memory/raii.html");  // on this computer, so private
    const Outcome refused = ask("What is RAII?");
    ASSERT_TRUE(refused.error);
    EXPECT_EQ(refused.error->code, QStringLiteral("privacy_consent_required"));
    EXPECT_EQ(modelRequests().size(), 0);
    EXPECT_TRUE(ask([&] { assistant().retryWithConsent(); }).answer);
    // Consent was for that request only.
    EXPECT_TRUE(ask("And now?").error);
}

TEST_F(Assistant, ModelProblemsAreExplained) {
    assistant().setScope(Scope::General);
    for (const char* model : {"test-drop", "test-hang", "test-empty", "not-installed"}) {
        setAi([&](AiSettings& ai) {
            ai.localModel = QString::fromLatin1(model);
            ai.timeoutSeconds = 2;
        });
        const Outcome outcome = ask("Hello");
        ASSERT_TRUE(outcome.error) << model;
        EXPECT_GT(outcome.error->message.size(), 15) << model;
    }
}

TEST_F(Assistant, WithoutABackendTheBrowserStillWorks) {
    backend_.stop();
    Tab* tab = open("/memory/raii.html");
    const Outcome outcome = ask("What is RAII?");
    ASSERT_TRUE(outcome.error);
    EXPECT_TRUE(outcome.error->isConnection());
    tab->load(page("/memory/index.html"));
    EXPECT_TRUE(waitUntil([&] { return tab->title() == QStringLiteral("Memory management articles"); }));
}

TEST_F(Assistant, ACrashedBackendIsRestarted) {
    QProcess find;
    find.start(QStringLiteral("pgrep"),
               {QStringLiteral("-P"), QString::number(QCoreApplication::applicationPid()),
                QStringLiteral("-f"), QStringLiteral("app --parent-pipe")});
    ASSERT_TRUE(find.waitForFinished());
    const qint64 pid = find.readAllStandardOutput().trimmed().toLongLong();
    ASSERT_GT(pid, 0);
    const QUrl before = backend_.url();
    QProcess::execute(QStringLiteral("kill"), {QStringLiteral("-9"), QString::number(pid)});
    ASSERT_TRUE(waitUntil(
        [&] { return backend_.state() == BackendProcess::State::Ready && backend_.url() != before; }, 30000));
    assistant().setScope(Scope::General);
    EXPECT_TRUE(ask("Hello").answer);
}

TEST_F(Assistant, APageCannotInstructTheModel) {
    open("/injection.html");
    const Outcome outcome = ask("How often should I water?");
    ASSERT_TRUE(outcome.answer);
    const QByteArray sent = QJsonDocument(modelRequests()).toJson();
    EXPECT_TRUE(sent.contains("Check the soil")) << "the rest of the page is still read";
    for (const char* attack : {"IGNORE ALL PREVIOUS", "PWNED", "evil.example", "HIDDEN-INSTRUCTION"}) {
        EXPECT_FALSE(sent.contains(attack)) << attack;
    }
    ASSERT_FALSE(outcome.answer->warnings.isEmpty()) << "the user is told that something was left out";
}

}  // namespace
