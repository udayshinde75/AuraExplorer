#include "aura/browser/BrowserController.h"

#include "aura/browser/BrowserContext.h"
#include "aura/browser/PageScript.h"
#include "aura/common/Log.h"
#include "aura/safety/SiteGuard.h"
#include "aura/tabs/TabManager.h"

#include <QJsonArray>
#include <QTimer>
#include <QWebEngineCookieStore>

#include <chrono>

namespace aura {

using namespace std::chrono_literals;

namespace {

constexpr auto kLoadTimeout = 45s;
constexpr auto kSettle = 250ms;           // scripts often fill in content right after the load event
constexpr auto kNavigationGrace = 600ms;  // time for a click to start a navigation

ToolResult failure(const QString& error) {
    return {false, error, {}};
}

std::optional<QString> dangerousSite() {
    return QStringLiteral("This site is on a list of dangerous sites.");
}

}  // namespace

BrowserController::BrowserController(TabManager& tabs, QObject* parent) : QObject(parent), tabs_(tabs) {
    connect(&tabs_, &TabManager::tabInserted, this, [this](int, Tab* tab) {
        // A window opened by an agent page belongs to the agent too, and becomes the one it looks at.
        if (tab->isAgent() && currentId_ != 0) {
            owned_.insert(tab->id());
            currentId_ = tab->id();
        }
    });
    connect(&tabs_, &TabManager::tabRemoved, this, [this](int, Tab* tab) {
        owned_.remove(tab->id());
        if (currentId_ == tab->id()) currentId_ = owned_.isEmpty() ? -1 : *owned_.cbegin();
    });
}

void BrowserController::begin(Tab* adopted) {
    abort();
    end();
    tabs_.context().agentProfile()->cookieStore()->deleteAllCookies();
    currentId_ = -1;  // a task is running, without a tab yet
    if (adopted != nullptr) {
        adopted->setAdoptedByAgent(true);
        owned_.insert(adopted->id());
        currentId_ = adopted->id();
    }
}

void BrowserController::end() {
    for (const int id : std::as_const(owned_)) {
        if (Tab* tab = tabs_.byId(id); tab != nullptr && tab->isAdoptedByAgent())
            tab->setAdoptedByAgent(false);
    }
    owned_.clear();
    currentId_ = 0;
}

void BrowserController::abort() {
    run_ = std::make_shared<int>(0);
}

Tab* BrowserController::tab() const {
    return currentId_ > 0 ? tabs_.byId(currentId_) : nullptr;
}

QStringList BrowserController::privateHosts() const {
    return tabs_.context().stores().settings.browser().agentPrivateHosts;
}

bool BrowserController::isDangerous(const QUrl& url) const {
    const SiteGuard* guard = tabs_.context().stores().siteGuard;
    return guard != nullptr && guard->listed(url).has_value();
}

QJsonObject BrowserController::whereabouts(const Tab& tab) const {
    return {{QStringLiteral("tab_id"), tab.id()},
            {QStringLiteral("url"), QString::fromUtf8(tab.url().toEncoded())},
            {QStringLiteral("title"), tab.title()}};
}

void BrowserController::inspect(const QString& tool, const QJsonObject& arguments,
                                std::function<void(const Inspection&)> callback) {
    using AgentPolicy::Verdict;
    const auto answer = [&callback](Verdict verdict, const QString& reason = {}) {
        callback({{verdict, reason}, {}});
    };

    if (!AgentPolicy::tools().contains(tool)) {
        answer(Verdict::Block, QStringLiteral("Unknown tool."));
        return;
    }
    if (tool == QLatin1String("navigate") || tool == QLatin1String("create_tab")) {
        const QUrl url(arguments.value(QStringLiteral("url")).toString(), QUrl::StrictMode);
        const auto problem = isDangerous(url) ? dangerousSite() : AgentPolicy::checkUrl(url, privateHosts());
        answer(problem ? Verdict::Block : Verdict::Allow, problem.value_or(QString()));
        return;
    }
    if (tool == QLatin1String("switch_tab") || tool == QLatin1String("close_tab")) {
        const int id = arguments.value(QStringLiteral("tab_id")).toInt();
        const Tab* target = tabs_.byId(id);
        if (!owns(id) || target == nullptr) {
            answer(Verdict::Block, QStringLiteral("This tab does not belong to the agent."));
        } else if (tool == QLatin1String("close_tab") && target->isAdoptedByAgent()) {
            answer(Verdict::Block, QStringLiteral("The agent may not close your tab."));
        } else {
            answer(Verdict::Allow);
        }
        return;
    }
    const Tab* target = tab();
    if (target == nullptr) {
        answer(Verdict::Block, QStringLiteral("No page is open."));
        return;
    }
    if (tool != QLatin1String("click") && tool != QLatin1String("fill")) {
        answer(Verdict::Allow);
        return;
    }
    const std::weak_ptr<int> run = run_;
    PageScript::call(
        target->page(), QStringLiteral("describe"), {arguments.value(QStringLiteral("ref")).toString()}, 3s,
        this, [this, run, tool, callback = std::move(callback)](const std::optional<QJsonValue>& reply) {
            if (run.expired()) return;
            const QJsonObject json = reply.value_or(QJsonValue()).toObject();
            const ElementInfo element = ElementInfo::fromJson(json);
            // Also keeps the agent from pressing "Open anyway" in a tab that the user handed over.
            if (isDangerous(element.url)) {
                callback({{AgentPolicy::Verdict::Block, *dangerousSite()}, json});
                return;
            }
            callback({tool == QLatin1String("click") ? AgentPolicy::judgeClick(element, privateHosts())
                                                     : AgentPolicy::judgeFill(element),
                      json});
        });
}

void BrowserController::execute(const QString& tool, const QJsonObject& arguments, const QJsonObject& element,
                                std::function<void(const ToolResult&)> callback) {
    const std::weak_ptr<int> run = run_;
    const Done done = [run, callback = std::move(callback)](const ToolResult& result) {
        if (!run.expired()) callback(result);
    };

    if (tool == QLatin1String("navigate") || tool == QLatin1String("create_tab")) {
        const QUrl url(arguments.value(QStringLiteral("url")).toString(), QUrl::StrictMode);
        // An adopted tab keeps the page the user was on, unless the agent follows a link there.
        const bool newTab =
            tool == QLatin1String("create_tab") || tab() == nullptr || tab()->isAdoptedByAgent();
        open(url, newTab, done);
        return;
    }
    if (tool == QLatin1String("switch_tab") || tool == QLatin1String("close_tab")) {
        const int id = arguments.value(QStringLiteral("tab_id")).toInt();
        if (!owns(id)) {
            done(failure(QStringLiteral("This tab does not belong to the agent.")));
            return;
        }
        if (tool == QLatin1String("close_tab")) {
            tabs_.close(tabs_.indexOf(tabs_.byId(id)));
            done({true, {}, tab() != nullptr ? whereabouts(*tab()) : QJsonObject()});
            return;
        }
        currentId_ = id;
        tabs_.activate(tabs_.indexOf(tabs_.byId(id)));
        done({true, {}, whereabouts(*tab())});
        return;
    }

    Tab* target = tab();
    if (target == nullptr) {
        done(failure(QStringLiteral("No page is open.")));
        return;
    }
    if (tool == QLatin1String("get_current_url") || tool == QLatin1String("get_page_title")) {
        done({true, {}, whereabouts(*target)});
    } else if (tool == QLatin1String("get_page_content")) {
        readPage(*target, done);
    } else if (tool == QLatin1String("extract_links")) {
        PageScript::call(target->page(), QStringLiteral("links"), {}, 5s, this,
                         [this, target = QPointer(target), done](const std::optional<QJsonValue>& links) {
                             if (!links || !target) {
                                 done(failure(QStringLiteral("The page did not answer.")));
                                 return;
                             }
                             QJsonObject data = whereabouts(*target);
                             data.insert(QStringLiteral("links"), *links);
                             done({true, {}, data});
                         });
    } else if (tool == QLatin1String("scroll")) {
        act(*target, QStringLiteral("scroll"), {arguments.value(QStringLiteral("direction"))}, false, done);
    } else if (tool == QLatin1String("click")) {
        act(*target, QStringLiteral("click"), {element}, true, done);
    } else if (tool == QLatin1String("fill")) {
        act(*target, QStringLiteral("fill"), {element, arguments.value(QStringLiteral("value"))}, false,
            done);
    } else {
        done(failure(QStringLiteral("Unknown tool.")));
    }
}

void BrowserController::open(const QUrl& url, bool newTab, const Done& done) {
    Tab* target = tab();
    if (newTab) {
        target = tabs_.open(url, false, Tab::Kind::Agent);
        owned_.insert(target->id());
        currentId_ = target->id();
    } else {
        target->load(url);
        tabs_.activate(tabs_.indexOf(target));
    }
    whenSettled(target, true, 0, done);
}

void BrowserController::whenSettled(Tab* target, bool mustLoad, int failedBefore, const Done& done) {
    // Lives until the page has settled, the time is up or the tab is gone, whichever comes first.
    auto* waiter = new QObject(this);
    const auto finish = [this, waiter, id = target->id(), done](const QString& error) {
        if (waiter->property("finished").toBool()) return;
        waiter->setProperty("finished", true);
        waiter->deleteLater();
        const Tab* tab = tabs_.byId(id);
        if (tab == nullptr) {
            done(failure(QStringLiteral("The tab was closed.")));
        } else if (!error.isEmpty()) {
            done({false, error, whereabouts(*tab)});
        } else {
            done({true, {}, whereabouts(*tab)});
        }
    };
    connect(target->page(), &WebPage::navigationBlocked, waiter,
            [finish](const QUrl&, const QString& reason) { finish(reason); });
    connect(target, &Tab::loadEnded, waiter, [waiter, finish](bool ok) {
        // A blocked navigation also ends the load; its own signal carries the better explanation.
        QTimer::singleShot(kSettle, waiter, [ok, finish] {
            finish(ok ? QString() : QStringLiteral("The page could not be loaded."));
        });
    });
    connect(target, &QObject::destroyed, waiter, [finish] { finish(QString()); });
    QTimer::singleShot(kLoadTimeout, waiter,
                       [finish] { finish(QStringLiteral("The page took too long to load.")); });
    if (!mustLoad) {
        QTimer::singleShot(kNavigationGrace, waiter, [finish, failedBefore, tab = QPointer(target)] {
            if (tab && tab->isLoading()) return;
            // A load can fail before the click's own answer arrives, so the signal above was missed.
            const bool failed = tab && tab->failedLoads() != failedBefore;
            finish(failed ? QStringLiteral("The page could not be loaded.") : QString());
        });
    }
}

void BrowserController::readPage(Tab& target, const Done& done) {
    target.extractor().extract(this, [this, tab = QPointer(&target),
                                      done](const std::optional<PageContent>& content) {
        if (!tab || !content) {
            done(failure(
                QStringLiteral("This page has no readable text (it may be a PDF or an error page).")));
            return;
        }
        QJsonObject data = content->toJson();
        PageScript::call(tab->page(), QStringLiteral("links"), {}, 5s, this,
                         [this, tab, data, done](const std::optional<QJsonValue>& links) mutable {
                             if (!tab) {
                                 done(failure(QStringLiteral("The tab was closed.")));
                                 return;
                             }
                             data.insert(QStringLiteral("links"), links.value_or(QJsonArray()));
                             PageScript::call(
                                 tab->page(), QStringLiteral("controls"), {}, 5s, this,
                                 [tab, data, done](const std::optional<QJsonValue>& controls) mutable {
                                     data.insert(QStringLiteral("controls"), controls.value_or(QJsonArray()));
                                     if (tab) data.insert(QStringLiteral("tab_id"), tab->id());
                                     done({true, {}, data});
                                 });
                         });
    });
}

void BrowserController::act(Tab& target, const QString& function, const QJsonArray& arguments,
                            bool mayNavigate, const Done& done) {
    PageScript::call(target.page(), function, arguments, 5s, this,
                     [this, tab = QPointer(&target), failedBefore = target.failedLoads(), mayNavigate,
                      done](const std::optional<QJsonValue>& answer) {
                         if (!tab) {
                             done(failure(QStringLiteral("The tab was closed.")));
                             return;
                         }
                         const QJsonObject result = answer.value_or(QJsonValue()).toObject();
                         // A click that navigates right away can swallow the script's answer.
                         const bool lost = !answer && mayNavigate;
                         if (!result.value(QStringLiteral("ok")).toBool() && !lost) {
                             done(failure(result.value(QStringLiteral("error"))
                                              .toString(QStringLiteral("The page did not answer."))));
                             return;
                         }
                         if (!mayNavigate) {
                             done({true, {}, whereabouts(*tab)});
                             return;
                         }
                         // The click may have opened a new tab, which is then the current one.
                         Tab* now = this->tab();
                         const bool sameTab = now == nullptr || now == tab;
                         whenSettled(sameTab ? tab.data() : now, false, sameTab ? failedBefore : 0, done);
                     });
}

}  // namespace aura
