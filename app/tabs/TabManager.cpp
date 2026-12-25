#include "aura/tabs/TabManager.h"

#include "aura/browser/BrowserContext.h"
#include "aura/common/Log.h"
#include "aura/common/UrlUtils.h"

#include <algorithm>

namespace aura {

namespace {
constexpr int kSaveDelayMs = 800;
constexpr int kMaxClosed = 20;
}  // namespace

TabManager::TabManager(BrowserContext& context, QObject* parent) : QObject(parent), context_(context) {
    saveTimer_.setSingleShot(true);
    saveTimer_.setInterval(kSaveDelayMs);
    connect(&saveTimer_, &QTimer::timeout, this, &TabManager::saveSession);
}

TabManager::~TabManager() {
    if (saveTimer_.isActive()) saveSession();
    blockSignals(true);
}

Tab* TabManager::at(int index) const {
    return index >= 0 && index < count() ? tabs_[static_cast<size_t>(index)].get() : nullptr;
}

int TabManager::indexOf(const Tab* tab) const {
    const auto it = std::find_if(tabs_.begin(), tabs_.end(), [tab](const auto& t) { return t.get() == tab; });
    return it == tabs_.end() ? -1 : int(it - tabs_.begin());
}

Tab* TabManager::byId(int id) const {
    const auto it = std::find_if(tabs_.begin(), tabs_.end(), [id](const auto& t) { return t->id() == id; });
    return it == tabs_.end() ? nullptr : it->get();
}

QUrl TabManager::homePage() const {
    const BrowserSettings& settings = context_.stores().settings.browser();
    return settings.homePage.isEmpty() ? url::startPage()
                                       : url::fromUserInput(settings.homePage, settings.searchTemplate);
}

Tab* TabManager::insert(int index, Tab::Kind kind) {
    auto owned = std::make_unique<Tab>(context_, kind);
    Tab* tab = owned.get();
    tab->page()->openWindow = [this, tab](QWebEnginePage::WebWindowType type) -> QWebEnginePage* {
        const bool background = type == QWebEnginePage::WebBrowserBackgroundTab;
        Tab* opened = insert(indexOf(tab) + 1, tab->isAgent() ? Tab::Kind::Agent : Tab::Kind::User);
        if (!background) activate(indexOf(opened));
        return opened->page();
    };
    connect(tab, &Tab::changed, this, [this, tab] {
        emit tabChanged(indexOf(tab), tab);
        if (session_ != nullptr && !saveTimer_.isActive()) saveTimer_.start();
    });
    if (!context_.isPrivate() && kind == Tab::Kind::User) {
        connect(tab, &Tab::visited, this, [this](const QUrl& url, const QString& title) {
            try {
                context_.stores().history.addVisit(url, title);
            } catch (const DatabaseError& error) {
                qCWarning(lcStorage) << "could not record a visit:" << error.what();
            }
        });
    }
    tabs_.insert(tabs_.begin() + index, std::move(owned));
    if (current_ >= index) ++current_;
    emit tabInserted(index, tab);
    return tab;
}

Tab* TabManager::open(const QUrl& url, bool background, Tab::Kind kind) {
    Tab* tab = insert(background && current_ >= 0 ? current_ + 1 : count(), kind);
    tab->load(url.isEmpty() ? homePage() : url);
    if (!background || current_ < 0) activate(indexOf(tab));
    return tab;
}

void TabManager::close(int index) {
    if (at(index) == nullptr) return;
    const std::unique_ptr<Tab> tab = std::move(tabs_[static_cast<size_t>(index)]);
    tabs_.erase(tabs_.begin() + index);
    if (!tab->isAgent() && !url::isInternal(tab->url())) {
        closed_.append({tab->url(), tab->title(), false});
        if (closed_.size() > kMaxClosed) closed_.removeFirst();
    }
    const bool wasCurrent = index == current_;
    if (index < current_ || current_ >= count()) --current_;
    emit tabRemoved(index, tab.get());
    if (session_ != nullptr) saveTimer_.start();
    if (tabs_.empty()) {
        current_ = -1;
        emit currentChanged(nullptr);
        emit allClosed();
    } else if (wasCurrent) {
        setCurrent(current_);
    }
}

Tab* TabManager::duplicate(int index) {
    const Tab* original = at(index);
    if (original == nullptr) return nullptr;
    Tab* copy = insert(index + 1, original->isAgent() ? Tab::Kind::Agent : Tab::Kind::User);
    copy->copyHistoryFrom(*original);
    activate(index + 1);
    return copy;
}

void TabManager::setCurrent(int index) {
    current_ = index;
    Tab* tab = at(index);
    emit currentChanged(tab);
    if (tab != nullptr) tab->loadPending();
    if (session_ != nullptr) saveTimer_.start();
}

void TabManager::activate(int index) {
    if (index != current_ && at(index) != nullptr) setCurrent(index);
}

void TabManager::activateNext() {
    if (count() > 1) activate((current_ + 1) % count());
}

void TabManager::activatePrevious() {
    if (count() > 1) activate((current_ + count() - 1) % count());
}

void TabManager::move(int from, int to) {
    if (from == to || at(from) == nullptr || at(to) == nullptr) return;
    const Tab* active = current();
    auto tab = std::move(tabs_[static_cast<size_t>(from)]);
    tabs_.erase(tabs_.begin() + from);
    tabs_.insert(tabs_.begin() + to, std::move(tab));
    current_ = indexOf(active);
    emit tabMoved(from, to);
    if (session_ != nullptr) saveTimer_.start();
}

void TabManager::reopenClosed() {
    if (!closed_.isEmpty()) open(closed_.takeLast().url);
}

bool TabManager::restore(SessionStore& store) {
    const QList<SessionTab> saved = store.load();
    int active = 0;
    for (const SessionTab& entry : saved) {
        if (!entry.url.isValid() || entry.url.isEmpty()) continue;
        Tab* tab = insert(count(), Tab::Kind::User);
        tab->setPending(entry.url, entry.title);
        if (entry.active) active = count() - 1;
    }
    if (tabs_.empty()) return false;
    setCurrent(active);
    return true;
}

void TabManager::persistTo(SessionStore& store) {
    session_ = &store;
    saveTimer_.start();
}

void TabManager::saveSession() {
    saveTimer_.stop();
    if (session_ == nullptr) return;
    QList<SessionTab> tabs;
    for (const auto& tab : tabs_) {
        // A blocked site is checked again next time, as the lists may have changed.
        const QUrl blocked = url::blockedAddress(tab->url());
        const QUrl url = blocked.isEmpty() ? tab->url() : blocked;
        if (tab->isAgent() || url.isEmpty()) continue;
        tabs.append({url, url == url::startPage() ? QString() : tab->title(), tab.get() == current()});
    }
    try {
        session_->save(tabs);
    } catch (const DatabaseError& error) {
        qCWarning(lcStorage) << "could not save the session:" << error.what();
    }
}

}  // namespace aura
