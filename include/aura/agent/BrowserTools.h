#pragma once

#include "aura/agent/AgentPolicy.h"

#include <QJsonObject>
#include <QObject>

#include <functional>

namespace aura {

struct ToolResult {
    bool ok = false;
    QString error;
    QJsonObject data;
};

/// What the agent can do to the browser. An interface, so that the agent's control flow can be tested
/// without a web engine.
class BrowserTools {
public:
    struct Inspection {
        AgentPolicy::Judgement judgement;
        /// The element as it was when judged. Execution refuses if it has changed since.
        QJsonObject element;
    };

    virtual ~BrowserTools() = default;

    /// Judges an action against the live page without doing anything.
    virtual void inspect(const QString& tool, const QJsonObject& arguments,
                         std::function<void(const Inspection&)> callback) = 0;
    virtual void execute(const QString& tool, const QJsonObject& arguments, const QJsonObject& element,
                         std::function<void(const ToolResult&)> callback) = 0;
    /// Ends whatever is running. Callbacks that are still open are dropped.
    virtual void abort() = 0;
};

}  // namespace aura
