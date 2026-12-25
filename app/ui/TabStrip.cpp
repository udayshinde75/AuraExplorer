#include "aura/ui/TabStrip.h"

#include "aura/common/UrlUtils.h"
#include "aura/tabs/TabManager.h"
#include "aura/ui/Theme.h"

#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QScopedValueRollback>
#include <QToolButton>

namespace aura {

TabStrip::TabStrip(TabManager& tabs, QWidget* parent) : QTabBar(parent), tabs_(tabs) {
    setObjectName(QStringLiteral("tabStrip"));
    setAccessibleName(tr("Tabs"));
    setMovable(true);
    setExpanding(false);
    setDrawBase(false);
    setElideMode(Qt::ElideRight);
    setUsesScrollButtons(true);
    setIconSize({16, 16});
    setFocusPolicy(Qt::TabFocus);

    connect(&tabs_, &TabManager::tabInserted, this, [this](int index, Tab* tab) {
        const QScopedValueRollback guard(syncing_, true);
        insertTab(index, QString());
        auto* close = new QToolButton(this);
        close->setIcon(theme::icon(QStringLiteral("close")));
        close->setIconSize({12, 12});
        close->setToolTip(tr("Close tab"));
        close->setAccessibleName(close->toolTip());
        close->setFocusPolicy(Qt::NoFocus);
        connect(close, &QToolButton::clicked, this, [this, tab] { tabs_.close(tabs_.indexOf(tab)); });
        setTabButton(index, QTabBar::RightSide, close);
        update(index, *tab);
    });
    connect(&tabs_, &TabManager::tabRemoved, this, [this](int index) {
        const QScopedValueRollback guard(syncing_, true);
        removeTab(index);
        if (tabs_.currentIndex() >= 0) setCurrentIndex(tabs_.currentIndex());
    });
    connect(&tabs_, &TabManager::tabMoved, this, [this](int from, int to) {
        if (syncing_) return;
        const QScopedValueRollback guard(syncing_, true);
        moveTab(from, to);
    });
    connect(&tabs_, &TabManager::tabChanged, this,
            [this](int index, const Tab* tab) { update(index, *tab); });
    connect(&tabs_, &TabManager::currentChanged, this, [this] {
        const QScopedValueRollback guard(syncing_, true);
        setCurrentIndex(tabs_.currentIndex());
    });
    connect(this, &QTabBar::currentChanged, this, [this](int index) {
        if (!syncing_) tabs_.activate(index);
    });
    connect(this, &QTabBar::tabMoved, this, [this](int from, int to) {
        if (syncing_) return;
        const QScopedValueRollback guard(syncing_, true);
        tabs_.move(from, to);
    });
}

void TabStrip::update(int index, const Tab& tab) {
    if (index < 0 || index >= count()) return;
    const bool agent = tab.isAgent() || tab.isAdoptedByAgent();
    QString title = tab.title().simplified();
    if (agent) title.prepend(tr("Agent: "));
    if (tab.hasCrashed()) title.prepend(tr("Crashed: "));
    title.replace(QLatin1Char('&'), QLatin1String("&&"));
    if (tabText(index) != title) setTabText(index, title);
    setTabIcon(index, tab.isLoading()       ? theme::icon(QStringLiteral("reload"))
                      : agent               ? theme::icon(QStringLiteral("agent"))
                      : tab.icon().isNull() ? theme::icon(QStringLiteral("page"))
                                            : tab.icon());
    setTabToolTip(
        index, QStringLiteral("<p>%1</p><p>%2</p>")
                   .arg(tab.title().toHtmlEscaped(), url::forDisplay(tab.url()).left(300).toHtmlEscaped()));
}

void TabStrip::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton) {
        tabs_.close(tabAt(event->position().toPoint()));
        return;
    }
    QTabBar::mouseReleaseEvent(event);
}

void TabStrip::mouseDoubleClickEvent(QMouseEvent* event) {
    if (tabAt(event->position().toPoint()) < 0) {
        tabs_.open();
    } else {
        QTabBar::mouseDoubleClickEvent(event);
    }
}

void TabStrip::contextMenuEvent(QContextMenuEvent* event) {
    Tab* tab = tabs_.at(tabAt(event->pos()));
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->addAction(tr("New tab"), &tabs_, [this] { tabs_.open(); });
    if (tab != nullptr) {
        // Bound to the tab: the menu entry does nothing once the tab is gone.
        menu->addAction(tr("Reload"), tab, [tab] { tab->page()->triggerAction(QWebEnginePage::Reload); });
        menu->addAction(tr("Duplicate"), tab, [this, tab] { tabs_.duplicate(tabs_.indexOf(tab)); });
        menu->addSeparator();
        menu->addAction(tr("Close"), tab, [this, tab] { tabs_.close(tabs_.indexOf(tab)); });
        QAction* others = menu->addAction(tr("Close other tabs"), tab, [this, tab] {
            for (int i = tabs_.count() - 1; i >= 0; --i) {
                if (tabs_.at(i) != tab) tabs_.close(i);
            }
        });
        others->setEnabled(tabs_.count() > 1);
    }
    QAction* reopen = menu->addAction(tr("Reopen closed tab"), &tabs_, &TabManager::reopenClosed);
    reopen->setEnabled(tabs_.canReopen());
    menu->popup(event->globalPos());
}

}  // namespace aura
