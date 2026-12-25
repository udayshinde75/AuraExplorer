#include "aura/agent/AgentRunner.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTest>

#include "HttpServer.h"
#include <gtest/gtest.h>

using namespace aura;
using test::HttpServer;
using test::Request;
using test::Response;
using Phase = AgentRunner::Phase;

namespace {

/// Records what would have been done to the browser.
class FakeTools : public BrowserTools {
public:
    AgentPolicy::Judgement judgement{AgentPolicy::Verdict::Allow, {}};
    QStringList executed;
    bool silent = false;
    int aborts = 0;

    void inspect(const QString&, const QJsonObject&,
                 std::function<void(const Inspection&)> callback) override {
        callback({judgement, {{QStringLiteral("ref"), QStringLiteral("e1")}}});
    }
    void execute(const QString& tool, const QJsonObject&, const QJsonObject& element,
                 std::function<void(const ToolResult&)> callback) override {
        executed << tool + QLatin1Char(':') + element.value(QStringLiteral("ref")).toString();
        if (!silent) callback({true, {}, {{QStringLiteral("url"), QStringLiteral("https://a.example/")}}});
    }
    void abort() override { ++aborts; }
};

class Runner : public testing::Test {
protected:
    void SetUp() override {
        api_.setEndpoint(server_.url(), "0123456789012345678901234567890123456789");
        server_.on(QStringLiteral("/api/v1/agent/plan"), [](const Request&) {
            return Response::json(
                R"({"task_id":"t1","status":"awaiting_plan_approval","stage":"plan","goal":"g","plan":[{"description":"d","url":""}]})");
        });
        server_.on(QStringLiteral("/api/v1/agent/execute"), [this](const Request& request) {
            events_.append(QJsonDocument::fromJson(request.body).object());
            return script_.isEmpty()
                       ? Response::json(
                             R"({"task_id":"t1","status":"completed","stage":"complete","result":"done"})")
                       : script_.takeFirst();
        });
    }
    static Response action(const char* tool, bool ask = false) {
        return Response::json(
            QByteArray(
                R"({"task_id":"t1","status":"running","stage":"execute","action":{"id":1,"step":0,"tool":")") +
            tool + R"(","arguments":{},"requires_approval":)" + (ask ? "true" : "false") +
            R"(,"approval_reason":"backend asks"}})");
    }
    bool reach(Phase phase) {
        return QTest::qWaitFor([&] { return runner_.phase() == phase; }, 4000);
    }
    void plan() {
        runner_.plan(QStringLiteral("do it"), {});
        ASSERT_TRUE(reach(Phase::AwaitingPlan));
    }
    QJsonObject observation(int index = -1) const {
        return events_.value(index < 0 ? events_.size() - 1 : index)
            .value(QStringLiteral("observation"))
            .toObject();
    }

    HttpServer server_;
    ApiClient api_;
    FakeTools tools_;
    AgentRunner runner_{api_, tools_};
    QList<Response> script_;
    QList<QJsonObject> events_;
};

TEST_F(Runner, NothingRunsBeforeThePlanIsApproved) {
    script_ = {action("navigate")};
    plan();
    QTest::qWait(100);
    EXPECT_TRUE(tools_.executed.isEmpty());
    EXPECT_TRUE(events_.isEmpty());
    runner_.approvePlan();
    ASSERT_TRUE(reach(Phase::Finished));
    EXPECT_EQ(tools_.executed, QStringList{QStringLiteral("navigate:e1")});
    EXPECT_EQ(runner_.turn().result, QStringLiteral("done"));
}

TEST_F(Runner, TheBrowserCanDemandApprovalTheBackendDidNotAskFor) {
    script_ = {action("click")};
    tools_.judgement = {AgentPolicy::Verdict::Ask, QStringLiteral("browser asks")};
    plan();
    QSignalSpy asked(&runner_, &AgentRunner::approvalNeeded);
    runner_.approvePlan();
    ASSERT_TRUE(reach(Phase::AwaitingAction));
    EXPECT_TRUE(tools_.executed.isEmpty());
    EXPECT_TRUE(asked.at(0).at(1).toString().contains(QStringLiteral("browser asks")));
    runner_.answerApproval(true);
    ASSERT_TRUE(reach(Phase::Finished));
    EXPECT_EQ(tools_.executed.size(), 1);
    EXPECT_EQ(observation().value(QStringLiteral("approval")).toString(), QStringLiteral("approved"));
}

TEST_F(Runner, TheBackendsDemandIsKeptWhenTheBrowserSeesNoProblem) {
    script_ = {action("click", true)};
    plan();
    runner_.approvePlan();
    ASSERT_TRUE(reach(Phase::AwaitingAction));
    EXPECT_TRUE(tools_.executed.isEmpty());
}

TEST_F(Runner, ADeniedActionIsNotExecuted) {
    script_ = {action("click", true)};
    plan();
    runner_.approvePlan();
    ASSERT_TRUE(reach(Phase::AwaitingAction));
    runner_.answerApproval(false);
    ASSERT_TRUE(reach(Phase::Finished));
    EXPECT_TRUE(tools_.executed.isEmpty());
    EXPECT_EQ(observation().value(QStringLiteral("approval")).toString(), QStringLiteral("denied"));
    EXPECT_FALSE(observation().value(QStringLiteral("ok")).toBool());
}

TEST_F(Runner, ABlockedActionIsReportedAndCannotBeApproved) {
    script_ = {action("navigate", true)};
    tools_.judgement = {AgentPolicy::Verdict::Block, QStringLiteral("no")};
    plan();
    QSignalSpy asked(&runner_, &AgentRunner::approvalNeeded);
    runner_.approvePlan();
    ASSERT_TRUE(reach(Phase::Finished));
    EXPECT_TRUE(tools_.executed.isEmpty());
    EXPECT_EQ(asked.count(), 0);
    EXPECT_EQ(observation().value(QStringLiteral("error")).toString(), QStringLiteral("no"));
}

TEST_F(Runner, CancelStopsAtOnceAndIgnoresLateResults) {
    script_ = {action("navigate")};
    tools_.silent = true;
    plan();
    runner_.approvePlan();
    ASSERT_TRUE(reach(Phase::Acting));
    runner_.cancel();
    EXPECT_EQ(runner_.phase(), Phase::Finished);
    EXPECT_EQ(tools_.aborts, 1);
    ASSERT_TRUE(QTest::qWaitFor([&] { return events_.size() == 2; }, 3000));
    EXPECT_EQ(events_.last().value(QStringLiteral("event")).toString(), QStringLiteral("cancel"));
    QTest::qWait(100);
    EXPECT_EQ(runner_.turn().status, QStringLiteral("cancelled"));
}

TEST_F(Runner, AfterAModelFailureTheTaskWaitsAndCanBeResumed) {
    script_ = {
        Response::json(R"({"error":{"code":"provider_unavailable","message":"off","request_id":"r"}})", 503),
        Response::json(R"({"error":{"code":"conflict","message":"already recorded","request_id":"r"}})",
                       409)};
    plan();
    QSignalSpy failed(&runner_, &AgentRunner::failed);
    runner_.approvePlan();
    ASSERT_TRUE(QTest::qWaitFor([&] { return failed.count() == 1; }, 3000));
    EXPECT_TRUE(runner_.isActive());
    QTest::qWait(100);
    EXPECT_EQ(events_.size(), 1) << "it must not retry by itself";
    runner_.retry(QJsonObject{{QStringLiteral("provider"), QStringLiteral("openai")}});
    ASSERT_TRUE(reach(Phase::Finished));
    EXPECT_EQ(events_.last().value(QStringLiteral("event")).toString(), QStringLiteral("resume"));
    EXPECT_EQ(
        events_.last().value(QStringLiteral("ai")).toObject().value(QStringLiteral("provider")).toString(),
        QStringLiteral("openai"));
}

}  // namespace
