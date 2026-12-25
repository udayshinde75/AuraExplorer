#pragma once

#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>
#include <variant>

namespace aura {

struct Fallback {
    QString provider;
    QString model;
    bool sendsDataOffDevice = true;
};

struct ApiError {
    QString code;
    QString message;
    QString requestId;
    std::optional<Fallback> fallback;

    /// The connection to the backend itself failed, as opposed to an error it reported.
    bool isConnection() const { return code == QLatin1String("backend_unreachable"); }
    static ApiError fromJson(const QJsonObject& error);
};

template <typename T>
using Expected = std::variant<T, ApiError>;

struct SourceRef {
    int id = 0;
    QString title;
    QString url;
    QString heading;
    QString excerpt;
    QString documentId;
    std::optional<int> page;

    static SourceRef fromJson(const QJsonObject& json);
    QJsonObject toJson() const;
};

struct Answer {
    QString text;
    QString conversationId;
    QString provider;
    QString model;
    bool offDevice = false;
    bool found = true;
    QList<SourceRef> sources;
    QList<int> citations;
    QList<int> weakCitations;
    QStringList warnings;
    QString pageHash;
    int contextTokens = 0;
    bool truncated = false;
    double coverage = 1.0;
    double firstTokenMs = 0;
    double totalMs = 0;

    static Answer fromJson(const QJsonObject& json);
};

struct ProviderStatus {
    QString name;
    QString detail;
    QString version;
    bool configured = false;
    bool healthy = false;
    QStringList models;
    QStringList embeddingModels;

    static QList<ProviderStatus> listFromJson(const QJsonObject& json);
};

struct AgentAction {
    int id = 0;
    int step = 0;
    QString tool;
    QJsonObject arguments;
    QString label;  ///< what the page calls the element, for click and fill
    QString reason;
    bool requiresApproval = false;
    QString approvalReason;
};

struct AgentPlanStep {
    QString description;
    QString url;
};

struct AgentTurn {
    QString taskId;
    QString status;
    QString stage;
    QString goal;
    QString message;
    QString result;
    QString provider;
    QString model;
    QString savedDocumentId;
    QStringList warnings;
    QList<AgentPlanStep> plan;
    QList<SourceRef> sources;
    std::optional<AgentAction> action;

    bool isFinished() const;
    static AgentTurn fromJson(const QJsonObject& json);
};

QList<SourceRef> sourcesFromJson(const QJsonArray& array);

}  // namespace aura
