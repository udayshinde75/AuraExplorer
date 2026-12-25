#include "aura/ui/ActionRegistry.h"

#include "aura/ui/Theme.h"

#include <QMenu>
#include <QMenuBar>

namespace aura {

QAction* ActionRegistry::add(const QString& group, const QString& text, const QList<QKeySequence>& keys,
                             std::function<void()> run, const QString& icon) {
    auto* action = new QAction(text, &window_);
    action->setShortcuts(keys);
    if (!icon.isEmpty()) action->setIcon(theme::icon(icon));
    QObject::connect(action, &QAction::triggered, &window_, std::move(run));
    window_.addAction(action);  // makes the shortcut work without a visible menu
    for (Group& existing : groups_) {
        if (existing.title == group) {
            existing.actions.append(action);
            return action;
        }
    }
    groups_.append({group, {action}});
    return action;
}

QList<QAction*> ActionRegistry::all() const {
    QList<QAction*> actions;
    for (const Group& group : groups_) actions += group.actions;
    return actions;
}

void ActionRegistry::fill(QMenu& menu) const {
    for (const Group& group : groups_) menu.addMenu(group.title)->addActions(group.actions);
}

void ActionRegistry::fill(QMenuBar& bar) const {
    for (const Group& group : groups_) bar.addMenu(group.title)->addActions(group.actions);
}

}  // namespace aura
