#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <optional>

namespace aura {

/// A control on a page as the browser sees it right now, not as a model or the page describes it.
struct ElementInfo {
    bool found = false;
    bool visible = false;
    bool disabled = false;
    bool sensitive = false;
    bool download = false;
    QString kind;
    QString label;
    QUrl url;         // for links
    QUrl formAction;  // for controls in a form
    QJsonObject raw;

    static ElementInfo fromJson(const QJsonObject& json);
};

/// The browser's own judgement of an agent action. It is applied on top of the backend's: the stricter one
/// wins, so a backend that was fooled or broken cannot make the browser do something consequential silently.
namespace AgentPolicy {

enum class Verdict { Allow, Ask, Block };

struct Judgement {
    Verdict verdict = Verdict::Block;
    QString reason;
};

/// The reason why the agent may never open this address, or nullopt.
std::optional<QString> checkUrl(const QUrl& url, const QStringList& allowedPrivateHosts);

Judgement judgeClick(const ElementInfo& element, const QStringList& allowedPrivateHosts);
Judgement judgeFill(const ElementInfo& element);

/// The only tools that exist.
const QStringList& tools();

}  // namespace AgentPolicy

}  // namespace aura
