#include "aura/browser/BrowserController.h"

#include <QJsonArray>
#include <QJsonDocument>

#include "BrowserEnv.h"

using namespace aura;
using namespace aura::test;
using AgentPolicy::Verdict;

namespace {

class Controller : public BrowserTest {
protected:
    BrowserTools::Inspection inspect(const char* tool, const QJsonObject& arguments = {}) {
        std::optional<BrowserTools::Inspection> result;
        controller_.inspect(QString::fromLatin1(tool), arguments,
                            [&](const auto& inspection) { result = inspection; });
        EXPECT_TRUE(waitUntil([&] { return result.has_value(); }));
        return result.value_or(BrowserTools::Inspection{});
    }
    ToolResult execute(const char* tool, const QJsonObject& arguments = {}, const QJsonObject& element = {}) {
        std::optional<ToolResult> result;
        controller_.execute(QString::fromLatin1(tool), arguments, element,
                            [&](const auto& answer) { result = answer; });
        EXPECT_TRUE(waitUntil([&] { return result.has_value(); }, 40000));
        return result.value_or(ToolResult{});
    }
    /// Judges and executes, as the agent does.
    ToolResult run(const char* tool, const QJsonObject& arguments) {
        const auto inspection = inspect(tool, arguments);
        EXPECT_NE(inspection.judgement.verdict, Verdict::Block) << inspection.judgement.reason.toStdString();
        return execute(tool, arguments, inspection.element);
    }
    static QJsonObject link(const QUrl& url) { return {{QStringLiteral("url"), url.toString()}}; }
    QJsonObject control(const char* label) {
        const QJsonArray controls =
            execute("get_page_content").data.value(QStringLiteral("controls")).toArray();
        for (const QJsonValue& value : controls) {
            if (value.toObject().value(QStringLiteral("label")).toString().contains(QLatin1String(label))) {
                return {{QStringLiteral("ref"), value.toObject().value(QStringLiteral("ref"))}};
            }
        }
        ADD_FAILURE() << "no control " << label << " in " << QJsonDocument(controls).toJson().toStdString();
        return {};
    }
    void SetUp() override {
        connection_ = QObject::connect(&tabs(), &TabManager::tabInserted, &tabs(), [](int, Tab* tab) {
            tab->view()->resize(1000, 700);
            tab->view()->show();
        });
        controller_.begin(nullptr);
    }

    BrowserController controller_{tabs()};
    QMetaObject::Connection connection_;
};

TEST_F(Controller, ReadsPagesInItsOwnTabWithoutTheUsersLogin) {
    site_.on(QStringLiteral("/login"), [](const Request&) {
        Response response = Response::html("<title>in</title>");
        response.headers.emplace_back("Set-Cookie", "session=secret; Path=/");
        return response;
    });
    Tab* mine = open("/login");
    const ToolResult opened = execute("navigate", link(page("/memory/index.html")));
    ASSERT_TRUE(opened.ok) << opened.error.toStdString();
    EXPECT_EQ(tabs().count(), 2);
    EXPECT_TRUE(tabs().current()->isAgent());
    EXPECT_EQ(mine->url(), page("/login"));
    EXPECT_FALSE(site_.requests().last().headers.contains("cookie"));

    const ToolResult read = execute("get_page_content");
    ASSERT_TRUE(read.ok);
    EXPECT_EQ(read.data.value(QStringLiteral("links")).toArray().size(), 3);
    EXPECT_EQ(execute("get_page_title").data.value(QStringLiteral("title")).toString(),
              QStringLiteral("Memory management articles"));
}

TEST_F(Controller, ForbiddenAddressesAreBlocked) {
    for (const char* address : {"javascript:alert(1)", "file:///etc/passwd", "http://127.0.0.1:1/",
                                "http://169.254.169.254/", "data:text/html,x"}) {
        EXPECT_EQ(
            inspect("navigate", {{QStringLiteral("url"), QString::fromLatin1(address)}}).judgement.verdict,
            Verdict::Block)
            << address;
    }
    EXPECT_EQ(inspect("run_shell").judgement.verdict, Verdict::Block);
}

TEST_F(Controller, ARedirectToAForbiddenAddressIsStopped) {
    HttpServer inside;  // another port on this computer, which is not on the list
    site_.on(QStringLiteral("/r"), [&](const Request&) {
        return Response::redirect(inside.url(QStringLiteral("/memory/raii.html")).toEncoded());
    });
    const ToolResult result = execute("navigate", link(page("/r")));
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(inside.requests().size(), 0) << "the request must not even be sent";
}

TEST_F(Controller, AScriptCannotTakeTheAgentSomewhereForbidden) {
    HttpServer inside;
    site_.on(QStringLiteral("/s"), [&](const Request&) {
        return Response::html("<script>setTimeout(()=>location='" + inside.url().toEncoded() +
                              "',50)</script><p>x");
    });
    execute("navigate", link(page("/s")));
    QTest::qWait(500);
    EXPECT_EQ(inside.requests().size(), 0);
}

TEST_F(Controller, FillsAFieldAndSubmitsOnlyThroughAnAskedClick) {
    ASSERT_TRUE(execute("navigate", link(page("/form.html"))).ok);
    QJsonObject fill = control("Name");
    fill.insert(QStringLiteral("value"), QStringLiteral("Grüße \"quoted\" </script>"));
    EXPECT_EQ(inspect("fill", fill).judgement.verdict, Verdict::Allow);
    ASSERT_TRUE(run("fill", fill).ok);
    EXPECT_EQ(
        evaluate(tabs().current(), QStringLiteral("document.querySelector('[name=name]').value")).toString(),
        QStringLiteral("Grüße \"quoted\" </script>"));

    const auto send = inspect("click", control("Send message"));
    EXPECT_EQ(send.judgement.verdict, Verdict::Ask);
    EXPECT_TRUE(send.judgement.reason.contains(QStringLiteral("Send message")));
    EXPECT_EQ(site_.count(QStringLiteral("/sent.html")), 0);
    const ToolResult clicked = execute("click", {}, send.element);
    ASSERT_TRUE(clicked.ok) << clicked.error.toStdString();
    EXPECT_EQ(clicked.data.value(QStringLiteral("title")).toString(), QStringLiteral("Message sent"));
}

TEST_F(Controller, PasswordFieldsAreNotEvenListed) {
    ASSERT_TRUE(execute("navigate", link(page("/form.html"))).ok);
    const QJsonArray controls = execute("get_page_content").data.value(QStringLiteral("controls")).toArray();
    EXPECT_EQ(controls.size(), 4);
    EXPECT_FALSE(QJsonDocument(controls).toJson().contains("Password"));
}

TEST_F(Controller, AFieldThatTurnsIntoAPasswordFieldIsRefused) {
    ASSERT_TRUE(execute("navigate", link(page("/form.html"))).ok);
    const QJsonObject name = control("Name");
    evaluate(tabs().current(), QStringLiteral("document.querySelector('[name=name]').type='password';1"));
    EXPECT_EQ(inspect("fill", name).judgement.verdict, Verdict::Block);
}

TEST_F(Controller, AnElementThatChangedAfterApprovalIsNotClicked) {
    ASSERT_TRUE(execute("navigate", link(page("/form.html"))).ok);
    const auto approved = inspect("click", control("Send message"));
    evaluate(
        tabs().current(),
        QStringLiteral("document.querySelector('button[type=submit]').textContent='Delete my account';1"));
    const ToolResult clicked = execute("click", {}, approved.element);
    EXPECT_FALSE(clicked.ok);
    EXPECT_EQ(site_.count(QStringLiteral("/sent.html")), 0);
}

TEST_F(Controller, AnElementThatIsGoneIsNotClicked) {
    ASSERT_TRUE(execute("navigate", link(page("/form.html"))).ok);
    const QJsonObject counter = control("Pressed 0");
    evaluate(tabs().current(), QStringLiteral("document.querySelector('#counter').remove();1"));
    EXPECT_EQ(inspect("click", counter).judgement.verdict, Verdict::Block);
    EXPECT_EQ(inspect("click", {{QStringLiteral("ref"), QStringLiteral("e99999")}}).judgement.verdict,
              Verdict::Block);
}

TEST_F(Controller, AClickThatStaysOnThePageIsReportedQuickly) {
    ASSERT_TRUE(execute("navigate", link(page("/form.html"))).ok);
    ASSERT_TRUE(run("click", control("Pressed 0")).ok);
    EXPECT_EQ(evaluate(tabs().current(), QStringLiteral("document.querySelector('#counter').textContent"))
                  .toString(),
              QStringLiteral("Pressed 1"));
}

TEST_F(Controller, AClickToAPageThatCannotBeLoadedFails) {
    // The load fails so fast that it can be over before the answer to the click arrives.
    // The dead address must be an allowed one, or the agent's address rule stops the click first.
    BrowserSettings settings = stores_->settings.browser();
    settings.agentPrivateHosts << QStringLiteral("127.0.0.1:1");
    stores_->settings.setBrowser(settings);
    site_.on(QStringLiteral("/links"), [](const Request&) {
        return Response{200,
                        {{"Content-Type", "text/html"}},
                        "<p>Some text to read here.</p><a href='http://127.0.0.1:1/gone'>Gone</a>"
                        "<button type=button onclick='this.textContent=\"Pressed\"'>Press</button>"};
    });
    ASSERT_TRUE(execute("navigate", link(page("/links"))).ok);
    const QJsonArray links = execute("get_page_content").data.value(QStringLiteral("links")).toArray();
    ASSERT_EQ(links.size(), 1);
    const QJsonObject gone{{QStringLiteral("ref"), links[0].toObject().value(QStringLiteral("ref"))}};
    const ToolResult failed = execute("click", gone, inspect("click", gone).element);
    EXPECT_FALSE(failed.ok);
    EXPECT_EQ(failed.error, QStringLiteral("The page could not be loaded."));

    ASSERT_TRUE(execute("navigate", link(page("/links"))).ok);
    EXPECT_TRUE(run("click", control("Press")).ok) << "an earlier failure must not count again";
}

TEST_F(Controller, OnlyItsOwnTabsCanBeSwitchedToOrClosed) {
    Tab* mine = open("/memory/raii.html");
    ASSERT_TRUE(execute("create_tab", link(page("/memory/index.html"))).ok);
    const QJsonObject target{{QStringLiteral("tab_id"), mine->id()}};
    EXPECT_EQ(inspect("switch_tab", target).judgement.verdict, Verdict::Block);
    EXPECT_EQ(inspect("close_tab", target).judgement.verdict, Verdict::Block);
    EXPECT_FALSE(execute("close_tab", target).ok);
    EXPECT_EQ(tabs().count(), 2);
    const QJsonObject own{{QStringLiteral("tab_id"), tabs().current()->id()}};
    EXPECT_TRUE(execute("close_tab", own).ok);
    EXPECT_EQ(tabs().count(), 1);
}

TEST_F(Controller, AHandedOverTabIsReadButNotClosedOrReplaced) {
    Tab* mine = open("/memory/raii.html");
    controller_.begin(mine);
    EXPECT_TRUE(mine->isAdoptedByAgent());
    EXPECT_TRUE(execute("get_page_content").ok);
    EXPECT_EQ(inspect("close_tab", {{QStringLiteral("tab_id"), mine->id()}}).judgement.verdict,
              Verdict::Block);
    ASSERT_TRUE(execute("navigate", link(page("/memory/index.html"))).ok);
    EXPECT_EQ(mine->url(), page("/memory/raii.html"));
    controller_.end();
    EXPECT_FALSE(mine->isAdoptedByAgent());
}

TEST_F(Controller, DownloadsStartedByAgentPagesAreRefused) {
    site_.on(QStringLiteral("/d"), [](const Request&) {
        return Response{200,
                        {{"Content-Type", "application/octet-stream"},
                         {"Content-Disposition", "attachment; filename=\"x.bin\""}},
                        "1"};
    });
    controller_.execute(QStringLiteral("navigate"), link(page("/d")), {}, [](const auto&) {});
    ASSERT_TRUE(waitUntil([&] { return site_.count(QStringLiteral("/d")) > 0; }));
    QTest::qWait(500);
    EXPECT_FALSE(QFile::exists(dir_.filePath(QStringLiteral("downloads/x.bin"))));
}

TEST_F(Controller, AbortDropsWhatIsRunning) {
    site_.on(QStringLiteral("/slow"), [](const Request&) {
        Response response = Response::html("late");
        response.delayMs = 1500;
        return response;
    });
    bool answered = false;
    controller_.execute(QStringLiteral("navigate"), link(page("/slow")), {},
                        [&](const auto&) { answered = true; });
    QTest::qWait(200);
    controller_.abort();
    QTest::qWait(2500);
    EXPECT_FALSE(answered);
}

}  // namespace
