#include "aura/agent/AgentRunner.h"

#include "aura/common/Log.h"

namespace aura {

AgentRunner::AgentRunner(ApiClient& api, BrowserTools& tools, QObject* parent)
    : QObject(parent), api_(api), tools_(tools) {}

void AgentRunner::setPhase(Phase phase) {
    if (phase_ == phase) return;
    phase_ = phase;
    emit phaseChanged(phase);
}

void AgentRunner::plan(const QString& instruction, const Options& options) {
    if (isActive()) return;
    ++generation_;
    turn_ = {};
    setPhase(Phase::Planning);
    lastBody_ = {{QStringLiteral("instruction"), instruction},
                 {QStringLiteral("current_url"), QString::fromUtf8(options.currentUrl.toEncoded())},
                 {QStringLiteral("search_url"), options.searchUrl},
                 {QStringLiteral("max_steps"), options.maxSteps},
                 {QStringLiteral("ai"), options.ai}};
    request_ = api_.post(QStringLiteral("agent/plan"), lastBody_, this,
                         [this](const auto& reply) { receive(reply); });
}

void AgentRunner::send(const QJsonObject& body) {
    lastBody_ = body;
    setPhase(Phase::Thinking);
    request_ =
        api_.post(QStringLiteral("agent/execute"), body, this, [this](const auto& reply) { receive(reply); });
}

void AgentRunner::approvePlan() {
    if (phase_ != Phase::AwaitingPlan) return;
    send({{QStringLiteral("task_id"), turn_.taskId},
          {QStringLiteral("event"), QStringLiteral("approve_plan")}});
}

void AgentRunner::retry(const std::optional<QJsonObject>& ai) {
    if (lastBody_.isEmpty() || phase_ != Phase::Thinking) return;
    QJsonObject body = lastBody_;
    if (ai) body.insert(QStringLiteral("ai"), *ai);
    if (turn_.taskId.isEmpty()) {
        lastBody_ = body;
        setPhase(Phase::Planning);
        request_ = api_.post(QStringLiteral("agent/plan"), body, this,
                             [this](const auto& reply) { receive(reply); });
        return;
    }
    send(body);
}

void AgentRunner::cancel() {
    if (!isActive()) return;
    ++generation_;
    tools_.abort();
    if (request_) request_->abort();
    if (!turn_.taskId.isEmpty()) {
        api_.post(
            QStringLiteral("agent/execute"),
            {{QStringLiteral("task_id"), turn_.taskId}, {QStringLiteral("event"), QStringLiteral("cancel")}},
            this, [](const auto&) {});
    }
    turn_.status = QStringLiteral("cancelled");
    turn_.action.reset();
    setPhase(Phase::Finished);
    emit finished(turn_);
}

void AgentRunner::receive(const Expected<QJsonDocument>& reply) {
    if (const auto* error = std::get_if<ApiError>(&reply)) {
        // The backend may have recorded the last event before its model failed. In that case repeating the
        // event is refused, and the way to continue is 'resume'.
        const bool conflict = error->code == QLatin1String("conflict");
        const QString event = lastBody_.value(QStringLiteral("event")).toString();
        if (conflict && !event.isEmpty() && event != QLatin1String("resume")) {
            QJsonObject body{{QStringLiteral("task_id"), turn_.taskId},
                             {QStringLiteral("event"), QStringLiteral("resume")}};
            if (lastBody_.contains(QStringLiteral("ai")))
                body.insert(QStringLiteral("ai"), lastBody_.value(QStringLiteral("ai")));
            send(body);
            return;
        }
        setPhase(Phase::Thinking);
        emit failed(*error);
        return;
    }
    turn_ = AgentTurn::fromJson(std::get<QJsonDocument>(reply).object());
    if (turn_.isFinished()) {
        setPhase(Phase::Finished);
        emit finished(turn_);
    } else if (turn_.status == QLatin1String("awaiting_plan_approval")) {
        setPhase(Phase::AwaitingPlan);
        emit planReady(turn_);
    } else if (turn_.action) {
        handle(*turn_.action);
    } else {
        emit failed(
            {QStringLiteral("protocol"), QStringLiteral("The AI backend sent no next step."), {}, {}});
    }
}

void AgentRunner::handle(const AgentAction& action) {
    setPhase(Phase::Acting);
    emit actionStarted(action);
    tools_.inspect(action.tool, action.arguments,
                   [this, action, generation = generation_](const BrowserTools::Inspection& inspection) {
                       using AgentPolicy::Verdict;
                       if (generation != generation_) return;
                       inspection_ = inspection;
                       approval_ = QStringLiteral("not_required");
                       approvalReason_.clear();
                       if (inspection.judgement.verdict == Verdict::Block) {
                           qCInfo(lcAgent) << "blocked" << action.tool << inspection.judgement.reason;
                           report({false, inspection.judgement.reason, {}}, approval_, {});
                           return;
                       }
                       // Either side can demand approval; neither can waive the other's demand.
                       if (action.requiresApproval || inspection.judgement.verdict == Verdict::Ask) {
                           QStringList reasons{action.approvalReason, inspection.judgement.reason};
                           reasons.removeAll(QString());
                           approvalReason_ = reasons.join(QLatin1Char(' '));
                           setPhase(Phase::AwaitingAction);
                           emit approvalNeeded(action, approvalReason_);
                           return;
                       }
                       execute();
                   });
}

void AgentRunner::answerApproval(bool approved) {
    if (phase_ != Phase::AwaitingAction) return;
    if (!approved) {
        report({false, QStringLiteral("Denied by the user."), {}}, QStringLiteral("denied"), approvalReason_);
        return;
    }
    approval_ = QStringLiteral("approved");
    setPhase(Phase::Acting);
    execute();
}

void AgentRunner::execute() {
    const AgentAction action = *turn_.action;
    tools_.execute(action.tool, action.arguments, inspection_.element,
                   [this, generation = generation_](const ToolResult& result) {
                       if (generation == generation_) report(result, approval_, approvalReason_);
                   });
}

void AgentRunner::report(const ToolResult& result, const QString& approval, const QString& approvalReason) {
    emit actionFinished(*turn_.action, result.ok, result.error);
    send({{QStringLiteral("task_id"), turn_.taskId},
          {QStringLiteral("event"), QStringLiteral("observation")},
          {QStringLiteral("observation"),
           QJsonObject{{QStringLiteral("action_id"), turn_.action->id},
                       {QStringLiteral("ok"), result.ok},
                       {QStringLiteral("approval"), approval},
                       {QStringLiteral("approval_reason"), approvalReason.left(500)},
                       {QStringLiteral("error"), result.error.left(2000)},
                       {QStringLiteral("data"), result.data}}}});
}

}  // namespace aura
