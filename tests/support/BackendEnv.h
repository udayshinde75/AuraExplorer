#pragma once

#include "aura/ai/BackendProcess.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QPdfWriter>
#include <QProcess>

#include "BrowserEnv.h"

namespace aura::test {

/// The fake Ollama/OpenAI server from tests/fixtures: a test double, so that no model, key or network is
/// needed.
class FakeModels {
public:
    FakeModels() {
        process_.start(python(), {QStringLiteral(AURA_TEST_DIR "/fixtures/fake_llm_server.py")});
        while (process_.waitForReadyRead(10000)) {
            const QList<QByteArray> words = process_.readAllStandardOutput().split(' ');
            if (words.first() == "FAKE_LLM_READY") {
                url = "http://127.0.0.1:" + words.value(1).trimmed();
                return;
            }
        }
        ADD_FAILURE() << "the stand-in for the models did not start: "
                      << process_.readAllStandardError().toStdString();
    }
    ~FakeModels() { stop(); }
    void stop() {
        process_.closeWriteChannel();
        if (!process_.waitForFinished(3000)) process_.kill();
    }
    static QString python() {
        const QString chosen = qEnvironmentVariable("AURA_PYTHON");
        return chosen.isEmpty() ? QStringLiteral(AURA_TEST_DIR "/../backend/.venv/bin/python3") : chosen;
    }
    QByteArray url;

private:
    QProcess process_;
};

/// The browser with the real backend process behind it.
class BackendTest : public BrowserTest {
protected:
    static constexpr const char* kKey = "sk-test-abcdefghijklmnop";

    explicit BackendTest(bool persistent = false) : BrowserTest(persistent) {
        qputenv("AURA_OLLAMA_URL", models_.url);
        qputenv("AURA_OPENAI_BASE_URL", QByteArray(models_.url + "/v1"));
        qputenv("OPENAI_API_KEY", kKey);
        setAi([](AiSettings& ai) {
            ai.localModel = QStringLiteral("test-model");
            ai.cloudModel = QStringLiteral("gpt-test");
            ai.timeoutSeconds = 5;
        });
        connection_ = QObject::connect(&backend_, &BackendProcess::stateChanged, &api_, [this] {
            backend_.state() == BackendProcess::State::Ready
                ? api_.setEndpoint(backend_.url(), backend_.token())
                : api_.clearEndpoint();
        });
        startBackend();
    }
    ~BackendTest() override { QObject::disconnect(connection_); }

    void startBackend() {
        QString problem;
        auto config = BackendProcess::locate(dir_.path(), &problem);
        ASSERT_TRUE(config) << problem.toStdString();
        config->agentPrivateHosts = {site_.host()};
        backend_.start(*config);
        ASSERT_TRUE(waitUntil([&] { return backend_.state() == BackendProcess::State::Ready; }, 30000))
            << backend_.problem().toStdString();
    }
    template <typename Change>
    void setAi(Change change) {
        AiSettings ai = stores_->settings.ai();
        change(ai);
        stores_->settings.setAi(ai);
    }

    AssistantSession& assistant() { return workspace_->assistant(); }

    struct Outcome {
        std::optional<Answer> answer;
        std::optional<ApiError> error;
        QString streamed;
    };
    /// Runs a request of the assistant to its end.
    template <typename Action>
    Outcome ask(Action action) {
        Outcome outcome;
        QObject scope;
        QObject::connect(&assistant(), &AssistantSession::tokenReceived, &scope,
                         [&](const QString& text) { outcome.streamed += text; });
        QObject::connect(&assistant(), &AssistantSession::answerFinished, &scope,
                         [&](const Answer& answer) { outcome.answer = answer; });
        QObject::connect(&assistant(), &AssistantSession::failed, &scope,
                         [&](const ApiError& error) { outcome.error = error; });
        action();
        EXPECT_TRUE(waitUntil([&] { return outcome.answer || outcome.error; }, 20000));
        return outcome;
    }
    Outcome ask(const char* question) {
        return ask([&] { assistant().ask(QString::fromUtf8(question)); });
    }
    QJsonDocument get(const QString& path) {
        std::optional<QJsonDocument> result;
        api_.get(path, &api_, [&](const auto& reply) {
            const auto* error = std::get_if<ApiError>(&reply);
            EXPECT_EQ(error, nullptr) << (error != nullptr ? error->message.toStdString() : "");
            result = error != nullptr ? QJsonDocument() : std::get<QJsonDocument>(reply);
        });
        EXPECT_TRUE(waitUntil([&] { return result.has_value(); }));
        return result.value_or(QJsonDocument());
    }
    /// What the models were asked, in order.
    QJsonArray modelRequests() {
        QNetworkAccessManager network;
        std::unique_ptr<QNetworkReply> reply(
            network.get(QNetworkRequest(QUrl(QString::fromLatin1(models_.url + "/_requests")))));
        EXPECT_TRUE(waitUntil([&] { return reply->isFinished(); }));
        return QJsonDocument::fromJson(reply->readAll()).object().value(QStringLiteral("requests")).toArray();
    }

    QString writePdf(const QString& name, const QStringList& pages) {
        const QString path = dir_.filePath(name);
        QPdfWriter writer(path);
        writer.setTitle(QStringLiteral("Test document"));
        QPainter painter(&writer);
        for (int i = 0; i < pages.size(); ++i) {
            if (i > 0) writer.newPage();
            painter.drawText(QRect(300, 300, 8000, 12000), Qt::TextWordWrap, pages.at(i));
        }
        return path;
    }

    FakeModels models_;
    BackendProcess backend_;
    QMetaObject::Connection connection_;
};

}  // namespace aura::test
