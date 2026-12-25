#pragma once

#include "aura/storage/Stores.h"
#include "aura/tabs/Tab.h"

#include <QList>
#include <QObject>
#include <QTimer>

#include <memory>
#include <vector>

namespace aura {

class BrowserContext;

/// Owns the tabs of one window. Knows nothing about widgets; the UI follows its signals.
class TabManager : public QObject {
    Q_OBJECT
public:
    explicit TabManager(BrowserContext& context, QObject* parent = nullptr);
    ~TabManager() override;

    int count() const { return int(tabs_.size()); }
    Tab* at(int index) const;
    Tab* current() const { return at(current_); }
    int currentIndex() const { return current_; }
    int indexOf(const Tab* tab) const;
    Tab* byId(int id) const;
    BrowserContext& context() const { return context_; }

    /// An empty address opens the home page.
    Tab* open(const QUrl& url = {}, bool background = false, Tab::Kind kind = Tab::Kind::User);
    void close(int index);
    Tab* duplicate(int index);
    void activate(int index);
    void activateNext();
    void activatePrevious();
    void move(int from, int to);
    bool canReopen() const { return !closed_.isEmpty(); }
    void reopenClosed();
    QUrl homePage() const;

    /// Restores the tabs of the last session, loading only the active one. False if there were none.
    bool restore(SessionStore& store);
    /// Keeps `store` up to date from now on. Agent tabs are not part of a session.
    void persistTo(SessionStore& store);
    void saveSession();

signals:
    void tabInserted(int index, aura::Tab* tab);
    /// The tab is about to be destroyed.
    void tabRemoved(int index, aura::Tab* tab);
    void tabMoved(int from, int to);
    void tabChanged(int index, aura::Tab* tab);
    void currentChanged(aura::Tab* tab);
    void allClosed();

private:
    Tab* insert(int index, Tab::Kind kind);
    void setCurrent(int index);

    BrowserContext& context_;
    std::vector<std::unique_ptr<Tab>> tabs_;
    QList<SessionTab> closed_;
    SessionStore* session_ = nullptr;
    QTimer saveTimer_;
    int current_ = -1;
};

}  // namespace aura
