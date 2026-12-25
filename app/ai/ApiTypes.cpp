#include "aura/ai/ApiTypes.h"

#include <QJsonArray>

namespace aura {

namespace {

QString str(const QJsonObject& json, const char* key) {
    return json.value(QLatin1String(key)).toString();
}

QStringList strings(const QJsonValue& value) {
    QStringList result;
    const QJsonArray array = value.toArray();
    for (const QJsonValue& entry : array) result << entry.toString();
    return result;
}

QList<int> integers(const QJsonValue& value) {
    QList<int> result;
    const QJsonArray array = value.toArray();
    for (const QJsonValue& entry : array) result << entry.toInt();
    return result;
}

}  // namespace

ApiError ApiError::fromJson(const QJsonObject& error) {
    ApiError result{str(error, "code"), str(error, "message"), str(error, "request_id"), std::nullopt};
    if (result.code.isEmpty()) result.code = QStringLiteral("unknown");
    if (result.message.isEmpty())
        result.message = QStringLiteral("The AI backend reported an unknown error.");
    const QJsonObject offer =
        error.value(QStringLiteral("details")).toObject().value(QStringLiteral("fallback")).toObject();
    if (!offer.isEmpty()) {
        result.fallback = Fallback{str(offer, "provider"), str(offer, "model"),
                                   offer.value(QStringLiteral("sends_data_off_device")).toBool(true)};
    }
    return result;
}

SourceRef SourceRef::fromJson(const QJsonObject& json) {
    SourceRef ref;
    ref.id = json.value(QStringLiteral("id")).toInt();
    ref.title = str(json, "title");
    ref.url = str(json, "url");
    ref.heading = str(json, "heading");
    ref.excerpt = str(json, "excerpt");
    ref.documentId = str(json, "document_id");
    const QJsonValue page = json.value(QStringLiteral("page"));
    if (page.isDouble()) ref.page = page.toInt();
    return ref;
}

QJsonObject SourceRef::toJson() const {
    QJsonObject json{{QStringLiteral("id"), id},
                     {QStringLiteral("title"), title},
                     {QStringLiteral("url"), url},
                     {QStringLiteral("heading"), heading},
                     {QStringLiteral("excerpt"), excerpt}};
    if (page) json.insert(QStringLiteral("page"), *page);
    if (!documentId.isEmpty()) json.insert(QStringLiteral("document_id"), documentId);
    return json;
}

QList<SourceRef> sourcesFromJson(const QJsonArray& array) {
    QList<SourceRef> result;
    for (const QJsonValue& value : array) result << SourceRef::fromJson(value.toObject());
    return result;
}

Answer Answer::fromJson(const QJsonObject& json) {
    Answer answer;
    answer.text = str(json, "text");
    answer.conversationId = str(json, "conversation_id");
    answer.provider = str(json, "provider");
    answer.model = str(json, "model");
    answer.offDevice = json.value(QStringLiteral("off_device")).toBool();
    answer.found = json.value(QStringLiteral("found")).toBool(true);
    answer.sources = sourcesFromJson(json.value(QStringLiteral("sources")).toArray());
    answer.citations = integers(json.value(QStringLiteral("citations")));
    answer.weakCitations = integers(json.value(QStringLiteral("weak_citations")));
    answer.warnings = strings(json.value(QStringLiteral("warnings")));
    const QJsonObject context = json.value(QStringLiteral("context")).toObject();
    answer.pageHash = str(context, "page_hash");
    answer.contextTokens = context.value(QStringLiteral("tokens")).toInt();
    answer.truncated = context.value(QStringLiteral("truncated")).toBool();
    answer.coverage = context.value(QStringLiteral("coverage")).toDouble(1.0);
    const QJsonObject timings = json.value(QStringLiteral("timings")).toObject();
    answer.firstTokenMs = timings.value(QStringLiteral("first_token_ms")).toDouble();
    answer.totalMs = timings.value(QStringLiteral("total_ms")).toDouble();
    return answer;
}

QList<ProviderStatus> ProviderStatus::listFromJson(const QJsonObject& json) {
    QList<ProviderStatus> result;
    const QJsonArray array = json.value(QStringLiteral("providers")).toArray();
    for (const QJsonValue& value : array) {
        const QJsonObject entry = value.toObject();
        result.append({str(entry, "name"), str(entry, "detail"), str(entry, "version"),
                       entry.value(QStringLiteral("configured")).toBool(),
                       entry.value(QStringLiteral("healthy")).toBool(),
                       strings(entry.value(QStringLiteral("models"))),
                       strings(entry.value(QStringLiteral("embedding_models")))});
    }
    return result;
}

bool AgentTurn::isFinished() const {
    return status == QLatin1String("completed") || status == QLatin1String("failed") ||
           status == QLatin1String("cancelled");
}

AgentTurn AgentTurn::fromJson(const QJsonObject& json) {
    AgentTurn turn;
    turn.taskId = str(json, "task_id");
    turn.status = str(json, "status");
    turn.stage = str(json, "stage");
    turn.goal = str(json, "goal");
    turn.message = str(json, "message");
    turn.result = str(json, "result");
    turn.provider = str(json, "provider");
    turn.model = str(json, "model");
    turn.savedDocumentId = str(json, "saved_document_id");
    turn.warnings = strings(json.value(QStringLiteral("warnings")));
    const QJsonArray plan = json.value(QStringLiteral("plan")).toArray();
    for (const QJsonValue& value : plan) {
        turn.plan.append({str(value.toObject(), "description"), str(value.toObject(), "url")});
    }
    turn.sources = sourcesFromJson(json.value(QStringLiteral("sources")).toArray());
    if (const QJsonObject action = json.value(QStringLiteral("action")).toObject(); !action.isEmpty()) {
        turn.action = AgentAction{
            action.value(QStringLiteral("id")).toInt(), action.value(QStringLiteral("step")).toInt(),
            str(action, "tool"), action.value(QStringLiteral("arguments")).toObject(), str(action, "label"),
            str(action, "reason"),
            // If the field were ever missing, asking is the safe reading.
            action.value(QStringLiteral("requires_approval")).toBool(true), str(action, "approval_reason")};
    }
    return turn;
}

}  // namespace aura
