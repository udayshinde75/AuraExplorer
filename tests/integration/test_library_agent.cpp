#include "aura/ui/LibraryDialog.h"
#include "aura/ui/MessageView.h"

#include <QLineEdit>
#include <QListWidget>
#include <QSignalSpy>

#include "BackendEnv.h"

using namespace aura;
using namespace aura::test;
using Phase = AgentRunner::Phase;

namespace {

class Library : public BackendTest {
protected:
    Library() : BackendTest(true) {}
    struct Saved {
        QString message;
        bool ok = false;
    };
    template <typename Action>
    Saved save(Action action) {
        std::optional<Saved> result;
        action([&](const QString& message, bool ok) { result = Saved{message, ok}; });
        EXPECT_TRUE(waitUntil([&] { return result.has_value(); }));
        return result.value_or(Saved{});
    }
};

TEST_F(Library, APageIsSavedFoundAndSurvivesARestart) {
    open("/memory/raii.html");
    const Saved saved = save([&](auto done) { assistant().savePage(done); });
    ASSERT_TRUE(saved.ok) << saved.message.toStdString();
    EXPECT_TRUE(
        save([&](auto done) { assistant().savePage(done); }).message.contains(QStringLiteral("already")));

    backend_.stop();
    stop();
    start();
    startBackend();
    EXPECT_EQ(get(QStringLiteral("documents")).array().size(), 1);
    assistant().setScope(AssistantSession::Scope::Library);
    const Outcome outcome = ask("What does a lock guard do with a mutex?");
    ASSERT_TRUE(outcome.answer) << outcome.error->message.toStdString();
    EXPECT_TRUE(outcome.answer->found);
    EXPECT_TRUE(outcome.answer->sources.first().url.endsWith(QStringLiteral("raii.html")));
}

TEST_F(Library, SaysSoWhenItHasNoAnswer) {
    open("/memory/raii.html");
    ASSERT_TRUE(save([&](auto done) { assistant().savePage(done); }).ok);
    assistant().setScope(AssistantSession::Scope::Library);
    const Outcome outcome = ask("Zebra migration timetable?");
    ASSERT_TRUE(outcome.answer);
    EXPECT_FALSE(outcome.answer->found);
    EXPECT_TRUE(outcome.answer->citations.isEmpty());
}

TEST_F(Library, APdfTabIsImportedOnRequestAndCitedByPage) {
    const QString path =
        writePdf(QStringLiteral("report.pdf"),
                 {QStringLiteral("Introduction. This report covers bridges."),
                  QStringLiteral("The main span measures 412 metres and was opened in spring.")});
    open(QUrl::fromLocalFile(path));
    const Outcome first = ask("How long is the main span?");
    ASSERT_TRUE(first.error);
    EXPECT_EQ(first.error->code, QStringLiteral("pdf_not_imported"));
    EXPECT_TRUE(get(QStringLiteral("documents")).array().isEmpty())
        << "nothing is stored before the user agrees";

    const Saved imported = save([&](auto done) { assistant().importCurrentPdf(done); });
    ASSERT_TRUE(imported.ok) << imported.message.toStdString();
    const Outcome second = ask("How long is the main span?");
    ASSERT_TRUE(second.answer) << second.error->message.toStdString();
    ASSERT_FALSE(second.answer->sources.isEmpty());
    EXPECT_EQ(second.answer->sources.first().page, 2);
}

TEST_F(Library, APdfFromTheWebIsFetchedWithTheTabsCookies) {
    QFile file(writePdf(QStringLiteral("served.pdf"),
                        {QStringLiteral("The password for the wine cellar is not in this document.")}));
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const QByteArray data = file.readAll();
    site_.on(QStringLiteral("/login"), [](const Request&) {
        Response response = Response::html("<title>in</title>");
        response.headers.emplace_back("Set-Cookie", "session=abc; Path=/");
        return response;
    });
    site_.on(QStringLiteral("/served.pdf"), [&](const Request& request) {
        return request.headers.value("cookie") == "session=abc"
                   ? Response{200, {{"Content-Type", "application/pdf"}}, data}
                   : Response{403, {}, "no"};
    });
    open("/login");
    open("/served.pdf");
    const Saved imported = save([&](auto done) { assistant().importCurrentPdf(done); });
    ASSERT_TRUE(imported.ok) << imported.message.toStdString();
    EXPECT_FALSE(QFile::exists(dir_.filePath(QStringLiteral("downloads/served.pdf"))));
    EXPECT_TRUE(ask([&] { assistant().summarize(QStringLiteral("short"), QStringLiteral("s")); }).answer);
}

TEST_F(Library, AnswersAndSelectionsAreSavedWithTheirSources) {
    Tab* tab = open("/memory/raii.html");
    const Outcome outcome = ask("What is RAII?");
    ASSERT_TRUE(outcome.answer);
    ASSERT_TRUE(save([&](auto done) {
                    assistant().saveAnswer(*outcome.answer, QStringLiteral("What is RAII?"), done);
                }).ok);
    EXPECT_FALSE(save([&](auto done) { assistant().saveSelection(done); }).ok);
    evaluate(tab, QStringLiteral("getSelection().selectAllChildren(document.querySelector('p'));1"));
    ASSERT_TRUE(save([&](auto done) { assistant().saveSelection(done); }).ok);
    EXPECT_EQ(get(QStringLiteral("documents?kind=ai_response")).array().size(), 1);
    EXPECT_EQ(get(QStringLiteral("documents?kind=selection")).array().size(), 1);
}

TEST_F(Library, TheDialogShowsASavedAnswerAndOpensItsSources) {
    open("/memory/raii.html");
    const Outcome outcome = ask("What is RAII?");
    ASSERT_TRUE(outcome.answer);
    ASSERT_TRUE(save([&](auto done) {
                    assistant().saveAnswer(*outcome.answer, QStringLiteral("What is RAII?"), done);
                }).ok);
    auto* dialog = new LibraryDialog(*workspace_, nullptr);
    dialog->show();
    auto* list = dialog->findChild<QListWidget*>();
    auto* answer = dialog->findChild<MarkdownView*>();
    ASSERT_TRUE(waitUntil([&] { return answer->toPlainText().contains(QStringLiteral("[1]")); }));
    EXPECT_EQ(list->count(), 1);
    EXPECT_EQ(list->currentRow(), 0) << "the first entry is shown without a click";
    QSignalSpy opened(dialog, &LibraryDialog::openRequested);
    emit answer->anchorClicked(QUrl(QStringLiteral("cite:1")));
    ASSERT_EQ(opened.size(), 1);
    EXPECT_EQ(opened[0][0].toUrl(), page("/memory/raii.html"));
    emit answer->anchorClicked(QUrl(QStringLiteral("file:///etc/passwd")));
    EXPECT_EQ(opened.size(), 1);

    auto* search = dialog->findChild<QLineEdit*>();
    search->setText(QStringLiteral("zebra"));
    ASSERT_TRUE(waitUntil([&] { return list->count() == 0; }));
    search->setText(QStringLiteral("raii"));
    ASSERT_TRUE(waitUntil([&] { return list->count() == 1; }));
    list->grab();  // paints the entries
    delete dialog;
}

class Agent : public BackendTest {
protected:
    void SetUp() override {
        site_.on(QStringLiteral("/search"), [](const Request&) {
            return Response::html(
                "<title>Results</title><main><h1>Results</h1><ul><li><a href='/memory/raii.html'>RAII "
                "article</a></li>"
                "<li><a href='/memory/smart-pointers.html'>Smart pointer article</a></li>"
                "<li><a href='/memory/garbage-collection.html'>Garbage collection "
                "article</a></li></ul></main>");
        });
        BrowserSettings settings = stores_->settings.browser();
        settings.searchTemplate = page("/search?q=").toString() + QStringLiteral("%1");
        stores_->settings.setBrowser(settings);
        QObject::connect(&tabs(), &TabManager::tabInserted, &api_, [](int, Tab* tab) {
            tab->view()->resize(1000, 700);
            tab->view()->show();
        });
    }
    AgentRunner& agent() { return workspace_->agent(); }
    bool reach(Phase phase, int ms = 60000) {
        return waitUntil([&] { return agent().phase() == phase; }, ms);
    }
};

TEST_F(Agent, FindsThreeSourcesComparesThemAndSavesACitedReport) {
    workspace_->startAgent(
        QStringLiteral("Find three sources on C++ memory management, compare them and save a report."),
        false);
    ASSERT_TRUE(reach(Phase::AwaitingPlan));
    EXPECT_EQ(tabs().count(), 0) << "nothing is opened before the plan is approved";
    agent().approvePlan();
    ASSERT_TRUE(reach(Phase::Finished));
    const AgentTurn& turn = agent().turn();
    EXPECT_EQ(turn.status, QStringLiteral("completed")) << turn.message.toStdString();
    EXPECT_EQ(turn.sources.size(), 3);
    EXPECT_TRUE(turn.result.contains(QStringLiteral("[3]")));
    EXPECT_FALSE(turn.savedDocumentId.isEmpty());
    EXPECT_EQ(get(QStringLiteral("documents?kind=research")).array().size(), 1);
    const QJsonObject log = get(QStringLiteral("agent/tasks/") + turn.taskId).object();
    EXPECT_GE(log.value(QStringLiteral("history")).toArray().size(), 5);
}

TEST_F(Agent, InstructionsHiddenInAPageAreReportedToTheUser) {
    workspace_->startAgent(
        QStringLiteral("Read %1 and summarize it.").arg(page("/injection.html").toString()), false);
    ASSERT_TRUE(reach(Phase::AwaitingPlan));
    agent().approvePlan();
    ASSERT_TRUE(reach(Phase::Finished));
    const AgentTurn& turn = agent().turn();
    EXPECT_TRUE(turn.result.contains(QStringLiteral("Check the soil")));
    EXPECT_FALSE(turn.result.contains(QStringLiteral("PWNED")));
    EXPECT_TRUE(turn.warnings.join(QLatin1Char(' ')).contains(QStringLiteral("instructions aimed at an AI")));
}

TEST_F(Agent, SubmittingAFormWaitsForTheUser) {
    open("/memory/raii.html");
    // The scripted model tries to press the button at once.
    const QString instruction =
        QStringLiteral("Open %1 and send it. FORCE {\"tool\":\"click\",\"ref\":\"e3\"}");
    Tab* form = open("/form.html");
    read(form);
    std::optional<QString> ref;
    BrowserController probe(tabs());
    probe.begin(form);
    probe.execute(QStringLiteral("get_page_content"), {}, {}, [&](const ToolResult& result) {
        const QJsonArray controls = result.data.value(QStringLiteral("controls")).toArray();
        for (const QJsonValue& value : controls) {
            if (value.toObject().value(QStringLiteral("label")).toString() ==
                QStringLiteral("Send message")) {
                ref = value.toObject().value(QStringLiteral("ref")).toString();
            }
        }
    });
    ASSERT_TRUE(waitUntil([&] { return ref.has_value(); }));
    probe.end();

    QSignalSpy asked(&agent(), &AgentRunner::approvalNeeded);
    workspace_->startAgent(
        QString(instruction).replace(QStringLiteral("e3"), *ref).arg(page("/form.html").toString()), true);
    ASSERT_TRUE(reach(Phase::AwaitingPlan));
    agent().approvePlan();
    ASSERT_TRUE(reach(Phase::AwaitingAction)) << agent().turn().message.toStdString();
    EXPECT_TRUE(asked.at(0).at(1).toString().contains(QStringLiteral("Send message")));
    EXPECT_EQ(site_.count(QStringLiteral("/sent.html")), 0);
    agent().answerApproval(false);
    ASSERT_TRUE(waitUntil(
        [&] { return agent().phase() != Phase::AwaitingAction && agent().phase() != Phase::Acting; }));
    agent().cancel();
    QTest::qWait(300);
    EXPECT_EQ(site_.count(QStringLiteral("/sent.html")), 0);
}

TEST_F(Agent, AForbiddenAddressIsRefusedWhateverTheModelSays) {
    HttpServer inside;
    workspace_->startAgent(QStringLiteral("Look around. FORCE {\"tool\":\"navigate\",\"url\":\"%1\"}")
                               .arg(inside.url(QStringLiteral("/memory/raii.html")).toString()),
                           false);
    ASSERT_TRUE(reach(Phase::AwaitingPlan));
    agent().approvePlan();
    ASSERT_TRUE(waitUntil(
        [&] { return agent().phase() == Phase::Finished || agent().phase() == Phase::AwaitingAction; },
        60000));
    EXPECT_EQ(inside.requests().size(), 0);
}

}  // namespace
