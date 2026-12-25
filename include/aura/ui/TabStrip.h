#pragma once

#include <QTabBar>

namespace aura {

class Tab;
class TabManager;

/// The row of tabs. A view of TabManager: it holds no state of its own.
class TabStrip : public QTabBar {
    Q_OBJECT
public:
    explicit TabStrip(TabManager& tabs, QWidget* parent = nullptr);

protected:
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    void update(int index, const Tab& tab);

    TabManager& tabs_;
    bool syncing_ = false;
};

}  // namespace aura
