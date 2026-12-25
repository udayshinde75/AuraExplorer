#pragma once

#include "aura/agent/BrowserTools.h"
#include "aura/ai/ApiClient.h"

#include <QNetworkReply>
#include <QObject>
#include <QPointer>

#include <optional>

namespace aura {

/// Runs one agent task: asks the backend for the next action, judges it, gets the user's approval where
/// needed, executes it and reports the outcome.
class AgentRunner : public QObject {
    Q_OBJECT
public:
    enum class Phase { Idle, Planning, AwaitingPlan, Thinking, AwaitingAction, Acting, Finished };
    Q_ENUM(Phase)

    AgentRunner(ApiClient& api, BrowserTools& tools, QObject* parent = nullptr);

    Phase phase() const { return phase_; }
    bool isActive() const { return phase_ != Phase::Idle && phase_ != Phase::Finished; }
    const AgentTurn& turn() const { return turn_; }

    struct Options {
        QUrl currentUrl;  // set only if the user handed over the current tab
        QString searchUrl;
        int maxSteps = 25;
        QJsonObject ai;
    };
    void plan(const QString& instruction, const Options& options);
    void approvePlan();
    void answerApproval(bool approved);
    /// Continues after a failure of the model provider, optionally with other settings.
    void retry(const std::optional<QJsonObject>& ai = std::nullopt);
    void cancel();

signals:
    void phaseChanged(aura::AgentRunner::Phase phase);
    void planReady(const aura::AgentTurn& turn);
    void actionStarted(const aura::AgentAction& action);
    void actionFinished(const aura::AgentAction& action, bool ok, const QString& note);
    void approvalNeeded(const aura::AgentAction& action, const QString& reason);
    void finished(const aura::AgentTurn& turn);
    /// The task is paused, not lost: retry() continues it.
    void failed(const aura::ApiError& error);

private:
    void setPhase(Phase phase);
    void send(const QJsonObject& body);
    void receive(const Expected<QJsonDocument>& reply);
    void handle(const AgentAction& action);
    void execute();
    void report(const ToolResult& result, const QString& approval, const QString& approvalReason);

    ApiClient& api_;
    BrowserTools& tools_;
    QPointer<QNetworkReply> request_;
    QJsonObject lastBody_;
    AgentTurn turn_;
    BrowserTools::Inspection inspection_;
    QString approval_;
    QString approvalReason_;
    Phase phase_ = Phase::Idle;
    int generation_ = 0;
};

}  // namespace aura
