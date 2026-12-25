#pragma once

#include <QObject>
#include <QPointer>
#include <QUrl>

namespace aura {

class Tab;
class TabManager;

/// Back, forward, reload, stop and "go to" for whichever tab is current, and the state the toolbar shows.
class NavigationController : public QObject {
    Q_OBJECT
public:
    struct State {
        QUrl url;
        QString title;
        bool canGoBack = false;
        bool canGoForward = false;
        bool loading = false;
        int progress = 0;
        bool crashed = false;
    };

    explicit NavigationController(TabManager& tabs, QObject* parent = nullptr);

    State state() const;

    void back();
    void forward();
    void reload(bool bypassCache = false);
    void stop();
    void home();
    /// Text from the address bar: an address or search words.
    void go(const QString& input);

signals:
    void stateChanged();

private:
    TabManager& tabs_;
};

}  // namespace aura
