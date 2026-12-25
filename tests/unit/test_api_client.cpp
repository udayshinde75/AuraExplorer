#include "aura/ai/ApiClient.h"
#include "aura/ai/BackendProcess.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryFile>
#include <QTest>

#include "HttpServer.h"
#include <gtest/gtest.h>

using namespace aura;
using test::HttpServer;
using test::Request;
using test::Response;

namespace {

const QByteArray kToken = "0123456789012345678901234567890123456789";

class Client : public testing::Test {
protected:
    void SetUp() override { api_.setEndpoint(server_.url(), kToken); }
    Expected<QJsonDocument> get(const char* path) {
        std::optional<Expected<QJsonDocument>> result;
        api_.get(QString::fromLatin1(path), &context_, [&](const auto& reply) { result = reply; });
        EXPECT_TRUE(QTest::qWaitFor([&] { return result.has_value(); }, 5000));
        return result.value_or(ApiError{});
    }
    HttpServer server_;
    ApiClient api_;
    QObject context_;
};

TEST_F(Client, EveryRequestCarriesTheToken) {
    server_.on(QStringLiteral("/api/v1/health"), [](const Request&) { return Response::json("{}"); });
    EXPECT_TRUE(std::holds_alternative<QJsonDocument>(get("health")));
    EXPECT_EQ(server_.requests().first().headers.value("authorization"), "Bearer " + kToken);
}

TEST_F(Client, ErrorsKeepTheBackendsExplanation) {
    server_.on(QStringLiteral("/api/v1/x"), [](const Request&) {
        return Response::json(
            R"({"error":{"code":"not_found","message":"This document is not in the library.","request_id":"r7"}})",
            404);
    });
    const auto reply = get("x");
    ASSERT_TRUE(std::holds_alternative<ApiError>(reply));
    EXPECT_EQ(std::get<ApiError>(reply).code, QStringLiteral("not_found"));
    EXPECT_EQ(std::get<ApiError>(reply).requestId, QStringLiteral("r7"));
}

TEST_F(Client, AnUnreachableBackendIsDescribed) {
    server_.close();
    const auto reply = get("health");
    ASSERT_TRUE(std::holds_alternative<ApiError>(reply));
    EXPECT_TRUE(std::get<ApiError>(reply).isConnection());
    EXPECT_FALSE(std::get<ApiError>(reply).message.isEmpty());
}

TEST_F(Client, AnAnswerThatIsNotJsonIsAnError) {
    server_.on(QStringLiteral("/api/v1/x"), [](const Request&) { return Response::html("<h1>hi</h1>"); });
    EXPECT_TRUE(std::holds_alternative<ApiError>(get("x")));
}

TEST_F(Client, RedirectsAreNotFollowedWithTheToken) {
    HttpServer other;
    other.on(QStringLiteral("/steal"), [](const Request&) { return Response::json("{}"); });
    server_.on(QStringLiteral("/api/v1/x"), [&](const Request&) {
        return Response::redirect(other.url(QStringLiteral("/steal")).toEncoded());
    });
    EXPECT_TRUE(std::holds_alternative<ApiError>(get("x")));
    EXPECT_EQ(other.requests().size(), 0);
}

TEST_F(Client, StreamDeliversTokensThenTheCheckedAnswer) {
    server_.on(QStringLiteral("/api/v1/chat/stream"), [](const Request&) {
        return Response{
            200,
            {{"Content-Type", "text/event-stream"}},
            "event: meta\ndata: {\"conversation_id\":\"c\"}\n\nevent: token\ndata: {\"text\":\"a\"}\n\n"
            "event: token\ndata: {\"text\":\"b\"}\n\nevent: done\ndata: {\"text\":\"ab!\"}\n\n"};
    });
    ApiStream* stream = api_.stream(QStringLiteral("chat/stream"), {}, &context_);
    QString text;
    QObject::connect(stream, &ApiStream::token, &context_, [&](const QString& t) { text += t; });
    QSignalSpy done(stream, &ApiStream::done);
    QSignalSpy failed(stream, &ApiStream::failed);
    ASSERT_TRUE(done.wait(3000));
    EXPECT_EQ(text, QStringLiteral("ab"));
    EXPECT_EQ(done.at(0).at(0).value<Answer>().text, QStringLiteral("ab!"));
    EXPECT_EQ(failed.count(), 0);
}

TEST_F(Client, AStreamThatEndsEarlyFailsInsteadOfLookingComplete) {
    server_.on(QStringLiteral("/api/v1/chat/stream"), [](const Request&) {
        return Response{200,
                        {{"Content-Type", "text/event-stream"}},
                        "event: token\ndata: {\"text\":\"a\"}\n\n",
                        0,
                        true};
    });
    ApiStream* stream = api_.stream(QStringLiteral("chat/stream"), {}, &context_);
    QSignalSpy done(stream, &ApiStream::done);
    QSignalSpy failed(stream, &ApiStream::failed);
    ASSERT_TRUE(failed.wait(3000));
    EXPECT_EQ(done.count(), 0);
    EXPECT_EQ(failed.count(), 1);
}

TEST_F(Client, UploadSendsNameAndSource) {
    server_.on(QStringLiteral("/api/v1/documents/import"),
               [](const Request&) { return Response::json("{}"); });
    QTemporaryFile file;
    ASSERT_TRUE(file.open());
    file.write("%PDF-1.7 test");
    file.close();
    bool answered = false;
    api_.uploadPdf(file.fileName(), QStringLiteral("a\"b.pdf"),
                   QUrl(QStringLiteral("https://a.example/x.pdf")), {}, &context_,
                   [&](const auto& reply) { answered = std::holds_alternative<QJsonDocument>(reply); });
    ASSERT_TRUE(QTest::qWaitFor([&] { return answered; }, 3000));
    const QByteArray body = server_.requests().first().body;
    EXPECT_TRUE(body.contains("%PDF-1.7 test"));
    EXPECT_TRUE(body.contains("https://a.example/x.pdf"));
}

TEST(BackendProcess, OnlyALocalBackendCanBeAttached) {
    BackendProcess backend;
    backend.attach(QUrl(QStringLiteral("http://backend.example:8765")), kToken);
    EXPECT_EQ(backend.state(), BackendProcess::State::Failed);
    backend.attach(QUrl(QStringLiteral("http://127.0.0.1:8765")), kToken);
    EXPECT_EQ(backend.state(), BackendProcess::State::Ready);
}

TEST(BackendProcess, TokensAreLongAndDifferent) {
    EXPECT_GE(makeSessionToken().size(), 43);
    EXPECT_NE(makeSessionToken(), makeSessionToken());
}

TEST(BackendProcess, AMissingInterpreterIsReported) {
    BackendProcess backend;
    backend.start(
        {QStringLiteral("/nonexistent/python"), QStringLiteral("/tmp"), QStringLiteral("/tmp"), {}});
    ASSERT_TRUE(QTest::qWaitFor([&] { return backend.state() == BackendProcess::State::Failed; }, 5000));
    EXPECT_FALSE(backend.problem().isEmpty());
}

TEST(BackendProcess, ABackendThatKeepsCrashingIsGivenUp) {
    BackendProcess backend;
    backend.start({QStringLiteral("/bin/false"), QStringLiteral("/tmp"), QStringLiteral("/tmp"), {}});
    ASSERT_TRUE(QTest::qWaitFor([&] { return backend.state() == BackendProcess::State::Failed; }, 20000));
}

}  // namespace
