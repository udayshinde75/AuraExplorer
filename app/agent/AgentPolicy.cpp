#include "aura/agent/AgentPolicy.h"

#include "aura/common/UrlUtils.h"

#include <QRegularExpression>

namespace aura {

ElementInfo ElementInfo::fromJson(const QJsonObject& json) {
    ElementInfo info;
    info.found = json.value(QStringLiteral("found")).toBool();
    info.visible = json.value(QStringLiteral("visible")).toBool();
    info.disabled = json.value(QStringLiteral("disabled")).toBool();
    info.sensitive = json.value(QStringLiteral("sensitive")).toBool(true);
    info.download = json.value(QStringLiteral("download")).toBool();
    info.kind = json.value(QStringLiteral("kind")).toString();
    info.label = json.value(QStringLiteral("label")).toString();
    info.url = QUrl(json.value(QStringLiteral("url")).toString());
    info.formAction = QUrl(json.value(QStringLiteral("formAction")).toString());
    info.raw = json;
    return info;
}

namespace AgentPolicy {

namespace {

// Some sites log out, delete or buy through a plain link. Matches whole words in the label or address.
bool soundsConsequential(const ElementInfo& element) {
    static const QRegularExpression words(
        QStringLiteral("(^|[^\\p{L}])(buy|purchase|order|checkout|pay|payment|donate|subscribe|unsubscribe|"
                       "delete|remove|"
                       "cancel|confirm|accept|approve|agree|transfer|send|submit|post|publish|reply|upload|"
                       "log ?-?_?out|sign ?-?_?out|log ?-?_?in|sign ?-?_?in|sign ?-?_?up|register|deactivate|"
                       "add-to-cart|add to (cart|basket))($|[^\\p{L}])"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    if (words.match(element.label).hasMatch() && element.label.size() < 40) return true;
    return words.match(element.url.path() + QLatin1Char(' ') + element.url.query()).hasMatch();
}

std::optional<Judgement> unusable(const ElementInfo& element) {
    if (!element.found)
        return Judgement{Verdict::Block, QStringLiteral("The element is not on the page any more.")};
    if (!element.visible) return Judgement{Verdict::Block, QStringLiteral("The element is not visible.")};
    if (element.disabled) return Judgement{Verdict::Block, QStringLiteral("The element is disabled.")};
    return std::nullopt;
}

}  // namespace

std::optional<QString> checkUrl(const QUrl& url, const QStringList& allowedPrivateHosts) {
    if (!url::isWeb(url)) return QStringLiteral("Only http and https addresses are allowed for the agent.");
    if (!url.userInfo().isEmpty()) return QStringLiteral("Addresses that contain credentials are blocked.");
    const QString host = url.host().toLower();
    const QString withPort = QStringLiteral("%1:%2").arg(host).arg(url.port());
    if (url::isPrivateHost(host) && !allowedPrivateHosts.contains(host) &&
        !allowedPrivateHosts.contains(withPort)) {
        return QStringLiteral("Addresses on this computer or a private network are blocked for the agent.");
    }
    return std::nullopt;
}

Judgement judgeClick(const ElementInfo& element, const QStringList& allowedPrivateHosts) {
    if (const auto problem = unusable(element)) return *problem;
    if (element.kind == QLatin1String("link")) {
        if (const auto problem = checkUrl(element.url, allowedPrivateHosts))
            return {Verdict::Block, *problem};
        if (element.download) return {Verdict::Block, QStringLiteral("The agent may not download files.")};
        if (soundsConsequential(element)) {
            return {Verdict::Ask,
                    QStringLiteral("The link \"%1\" may do more than open a page.").arg(element.label)};
        }
        return {Verdict::Allow, {}};
    }
    if (element.kind == QLatin1String("toggle") || element.kind == QLatin1String("tab"))
        return {Verdict::Allow, {}};
    // Unknown buttons are treated like submit buttons: what a script does with a click cannot be known.
    const QString target = element.formAction.host();
    const QString where =
        target.isEmpty() ? QString() : QStringLiteral(" It belongs to a form that goes to %1.").arg(target);
    return {Verdict::Ask, QStringLiteral("Pressing \"%1\" may submit or change something.%2")
                              .arg(element.label.left(80), where)};
}

Judgement judgeFill(const ElementInfo& element) {
    if (const auto problem = unusable(element)) return *problem;
    if (element.kind != QLatin1String("text input") && element.kind != QLatin1String("select")) {
        return {Verdict::Block, QStringLiteral("This element is not an input field.")};
    }
    if (element.sensitive) {
        return {Verdict::Block,
                QStringLiteral("The agent may not fill in passwords, codes, payment data or files.")};
    }
    return {Verdict::Allow, {}};
}

const QStringList& tools() {
    static const QStringList names{QStringLiteral("navigate"),       QStringLiteral("get_current_url"),
                                   QStringLiteral("get_page_title"), QStringLiteral("get_page_content"),
                                   QStringLiteral("extract_links"),  QStringLiteral("click"),
                                   QStringLiteral("fill"),           QStringLiteral("scroll"),
                                   QStringLiteral("create_tab"),     QStringLiteral("switch_tab"),
                                   QStringLiteral("close_tab")};
    return names;
}

}  // namespace AgentPolicy

}  // namespace aura
