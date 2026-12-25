#include "aura/browser/Workspace.h"

#include "aura/common/UrlUtils.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

namespace aura {

namespace {

/// The template for the address bar has %1 anywhere; the agent appends its query to the end.
QString agentSearchUrl(const QString& searchTemplate) {
    // DuckDuckGo's normal results need scripts and time; its HTML page is made for simple clients.
    if (searchTemplate.contains(QLatin1String("duckduckgo.com")))
        return QStringLiteral("https://duckduckgo.com/html/?q=");
    const qsizetype at = searchTemplate.indexOf(QLatin1String("%1"));
    return at < 0 ? searchTemplate : searchTemplate.left(at);
}

/// The start of a passage, short enough to survive differences in line breaks and markup.
QString searchable(const QString& excerpt) {
    const QString line = excerpt.trimmed().section(QLatin1Char('\n'), 0, 0).simplified();
    return line.section(QLatin1Char(' '), 0, 6);
}

}  // namespace

Workspace::Workspace(BrowserContext& context, ApiClient& api, QObject* parent)
    : QObject(parent),
      context_(context),
      api_(api),
      tabs_(context),
      navigation_(tabs_),
      assistant_(api, context.stores().settings, tabs_),
      controller_(tabs_),
      agent_(api, controller_) {
    connect(&tabs_, &TabManager::tabInserted, this, [this](int, Tab* tab) {
        connect(tab, &Tab::loadEnded, this, [this, tab](bool ok) {
            if (ok && tab->url() == url::startPage()) fillStartPage(*tab);
        });
    });
    connect(&agent_, &AgentRunner::finished, this, [this] { controller_.end(); });
}

void Workspace::startAgent(const QString& instruction, bool useCurrentTab) {
    if (agent_.isActive()) return;
    Tab* tab = useCurrentTab ? tabs_.current() : nullptr;
    if (tab != nullptr && url::isInternal(tab->url())) tab = nullptr;
    controller_.begin(tab);
    AgentRunner::Options options;
    if (tab != nullptr) options.currentUrl = tab->url();
    options.searchUrl = agentSearchUrl(settings().browser().searchTemplate);
    options.maxSteps = settings().browser().agentMaxSteps;
    options.ai = settings().ai().toJson();
    agent_.plan(instruction, options);
}

bool Workspace::showSource(const SourceRef& source) {
    QUrl target(source.url);
    if (!url::isWeb(target) && !target.isLocalFile()) return false;
    if (source.page) target.setFragment(QStringLiteral("page=%1").arg(*source.page));

    for (int i = 0; i < tabs_.count() && !source.page; ++i) {
        Tab* tab = tabs_.at(i);
        if (tab->isPending() ||
            tab->url().adjusted(QUrl::RemoveFragment) != target.adjusted(QUrl::RemoveFragment))
            continue;
        tabs_.activate(i);
        tab->page()->findText(searchable(source.excerpt));
        return true;
    }
    Tab* tab = tabs_.open(target);
    if (!source.page) {
        connect(
            tab, &Tab::loadEnded, tab,
            [tab, text = searchable(source.excerpt)](bool ok) {
                if (ok) tab->page()->findText(text);
            },
            Qt::SingleShotConnection);
    }
    return true;
}

void Workspace::fillStartPage(Tab& tab) {
    const auto entry = [](const QUrl& url, const QString& title) {
        return QJsonObject{{QStringLiteral("title"), title.isEmpty() ? url::forDisplay(url) : title},
                           {QStringLiteral("url"), QString::fromUtf8(url.toEncoded())},
                           {QStringLiteral("host"), url.host().isEmpty() ? url.scheme() : url.host()}};
    };
    QJsonArray bookmarks;
    QJsonArray recent;
    for (const Bookmark& bookmark : context_.stores().bookmarks.search({}, 8)) {
        bookmarks.append(entry(bookmark.url, bookmark.title));
    }
    if (!context_.isPrivate()) {
        for (const HistoryEntry& visit : context_.stores().history.search({}, 6)) {
            recent.append(entry(visit.url, visit.title));
        }
    }
    const QJsonObject data{{QStringLiteral("bookmarks"), bookmarks},
                           {QStringLiteral("recent"), recent},
                           {QStringLiteral("private"), context_.isPrivate()}};
    tab.page()->runJavaScript(
        QStringLiteral("auraFill(%1)")
            .arg(QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact))));
}

}  // namespace aura
