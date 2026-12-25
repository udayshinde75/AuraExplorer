#include "aura/navigation/NavigationController.h"

#include "aura/browser/BrowserContext.h"
#include "aura/common/UrlUtils.h"
#include "aura/tabs/TabManager.h"

#include <QWebEngineHistory>

namespace aura {

NavigationController::NavigationController(TabManager& tabs, QObject* parent) : QObject(parent), tabs_(tabs) {
    connect(&tabs_, &TabManager::currentChanged, this, &NavigationController::stateChanged);
    connect(&tabs_, &TabManager::tabChanged, this, [this](int, Tab* tab) {
        if (tab == tabs_.current()) emit stateChanged();
    });
}

NavigationController::State NavigationController::state() const {
    const Tab* tab = tabs_.current();
    if (tab == nullptr) return {};
    const QWebEngineHistory* history = tab->page()->history();
    return {tab->url(),       tab->title(),    history->canGoBack(), history->canGoForward(),
            tab->isLoading(), tab->progress(), tab->hasCrashed()};
}

void NavigationController::back() {
    if (const Tab* tab = tabs_.current()) tab->page()->history()->back();
}

void NavigationController::forward() {
    if (const Tab* tab = tabs_.current()) tab->page()->history()->forward();
}

void NavigationController::reload(bool bypassCache) {
    if (const Tab* tab = tabs_.current()) {
        tab->page()->triggerAction(bypassCache ? QWebEnginePage::ReloadAndBypassCache
                                               : QWebEnginePage::Reload);
    }
}

void NavigationController::stop() {
    if (const Tab* tab = tabs_.current()) tab->page()->triggerAction(QWebEnginePage::Stop);
}

void NavigationController::home() {
    if (Tab* tab = tabs_.current()) tab->load(tabs_.homePage());
}

void NavigationController::go(const QString& input) {
    const QUrl url = url::fromUserInput(input, tabs_.context().stores().settings.browser().searchTemplate);
    if (url.isEmpty()) return;
    if (Tab* tab = tabs_.current()) {
        tab->load(url);
    } else {
        tabs_.open(url);
    }
}

}  // namespace aura
