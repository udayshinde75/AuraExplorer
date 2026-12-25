#include "aura/ui/CommandPalette.h"

#include "aura/tabs/TabManager.h"
#include "aura/ui/Theme.h"

#include <QAction>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>

namespace aura {

namespace {
enum Role { kKind = Qt::UserRole, kIndex, kKeys };
enum Kind { kAction, kTab, kQuestion };
/// Draws the shortcut of a command at the right edge.
class ItemDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        QStyledItemDelegate::paint(painter, option, index);
        painter->save();
        painter->setPen(theme::color(QStringLiteral("dim")));
        painter->drawText(option.rect.adjusted(0, 0, -12, 0), Qt::AlignRight | Qt::AlignVCenter,
                          index.data(kKeys).toString());
        painter->restore();
    }
};

QIcon emptyIcon() {
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    return {pixmap};
}
}  // namespace

CommandPalette::CommandPalette(const QList<QAction*>& actions, TabManager& tabs, QWidget* parent)
    : QDialog(parent, Qt::Popup | Qt::FramelessWindowHint),
      actions_(actions),
      tabs_(tabs),
      search_(new QLineEdit(this)),
      list_(new QListWidget(this)) {
    setObjectName(QStringLiteral("palette"));
    setAttribute(Qt::WA_DeleteOnClose);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    search_->setPlaceholderText(tr("Type a command, a tab or a question"));
    search_->setAccessibleName(tr("Command palette"));
    search_->installEventFilter(this);
    list_->setFocusPolicy(Qt::NoFocus);
    list_->setItemDelegate(new ItemDelegate(list_));
    list_->setIconSize(QSize(16, 16));
    layout->addWidget(search_);
    layout->addWidget(list_);
    connect(search_, &QLineEdit::textChanged, this, &CommandPalette::fill);
    connect(search_, &QLineEdit::returnPressed, this, &CommandPalette::run);
    connect(list_, &QListWidget::itemClicked, this, &CommandPalette::run);
    fill();
    const int width = std::min(560, parent->width() - 40);
    resize(width, 400);
    move(parent->mapToGlobal(QPoint((parent->width() - width) / 2, 90)));
    search_->setFocus();
}

bool CommandPalette::matches(const QString& text, const QString& query) {
    const QStringList words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const QStringList wanted = query.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    return std::all_of(wanted.begin(), wanted.end(), [&words](const QString& part) {
        return std::any_of(words.begin(), words.end(), [&part](const QString& word) {
            return word.startsWith(part, Qt::CaseInsensitive);
        });
    });
}

void CommandPalette::fill() {
    list_->clear();
    const QString query = search_->text().trimmed();
    const auto add = [this](const QString& text, const QIcon& icon, Kind kind, int index,
                            const QString& keys = {}) {
        auto* item = new QListWidgetItem(icon.isNull() ? emptyIcon() : icon, text, list_);
        item->setData(kKeys, keys);
        item->setData(kKind, kind);
        item->setData(kIndex, index);
    };
    for (int i = 0; i < actions_.size(); ++i) {
        const QAction* action = actions_.at(i);
        QString name = action->text();
        name.remove(QLatin1Char('&'));
        if (!action->isEnabled() || name.isEmpty() || !matches(name, query)) continue;
        add(name, action->icon(), kAction, i, action->shortcut().toString(QKeySequence::NativeText));
    }
    if (!query.isEmpty()) {
        for (int i = 0; i < tabs_.count(); ++i) {
            const QString title = tabs_.at(i)->title();
            if (matches(title, query))
                add(tr("Go to tab: %1").arg(title), theme::icon(QStringLiteral("page")), kTab,
                    tabs_.at(i)->id());
        }
        add(tr("Ask: %1").arg(query), theme::icon(QStringLiteral("aura")), kQuestion, 0);
    }
    list_->setCurrentRow(0);
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event) {
    if (watched == search_ && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Down || key == Qt::Key_Up) {
            const int step = key == Qt::Key_Down ? 1 : -1;
            list_->setCurrentRow(std::clamp(list_->currentRow() + step, 0, std::max(0, list_->count() - 1)));
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void CommandPalette::run() {
    const QListWidgetItem* item = list_->currentItem();
    if (item == nullptr) return;
    const int kind = item->data(kKind).toInt();
    const int index = item->data(kIndex).toInt();
    const QString query = search_->text().trimmed();
    hide();
    close();
    if (kind == kAction) {
        actions_.at(index)->trigger();
    } else if (kind == kTab) {
        tabs_.activate(tabs_.indexOf(tabs_.byId(index)));
    } else {
        emit questionAsked(query);
    }
}

}  // namespace aura
