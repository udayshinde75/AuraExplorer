#pragma once

#include <QAction>
#include <QList>

#include <functional>

QT_BEGIN_NAMESPACE
class QMenu;
class QMenuBar;
class QWidget;
QT_END_NAMESPACE

namespace aura {

/// The commands of a window in one place. The menu, the menu bar, the shortcuts and the command palette are
/// all made from it. In key sequences "Ctrl" is Command on macOS, where Qt swaps the two.
class ActionRegistry {
public:
    explicit ActionRegistry(QWidget& window) : window_(window) {}

    QAction* add(const QString& group, const QString& text, const QList<QKeySequence>& keys,
                 std::function<void()> run, const QString& icon = {});

    QList<QAction*> all() const;
    void fill(QMenu& menu) const;
    void fill(QMenuBar& bar) const;

private:
    struct Group {
        QString title;
        QList<QAction*> actions;
    };
    QWidget& window_;
    QList<Group> groups_;
};

}  // namespace aura
