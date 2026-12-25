#include "aura/ui/MessageList.h"

#include <QScrollBar>
#include <QVBoxLayout>

namespace aura {

MessageList::MessageList(QWidget* parent) : QScrollArea(parent) {
    setWidgetResizable(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFocusPolicy(Qt::NoFocus);
    auto* content = new QWidget(this);
    column_ = new QVBoxLayout(content);
    column_->setContentsMargins(12, 12, 12, 12);
    column_->setSpacing(12);
    column_->addStretch(1);
    setWidget(content);

    QScrollBar* bar = verticalScrollBar();
    connect(bar, &QScrollBar::actionTriggered, this,
            [this, bar] { following_ = bar->sliderPosition() >= bar->maximum() - 24; });
    connect(bar, &QScrollBar::rangeChanged, this, [this, bar](int, int maximum) {
        if (following_) bar->setValue(maximum);
    });
}

void MessageList::add(QWidget* widget) {
    column_->insertWidget(column_->count() - 1, widget);
    scrollToEnd();
}

int MessageList::count() const {
    return column_->count() - 1;
}

void MessageList::clear() {
    while (column_->count() > 1) {
        const std::unique_ptr<QLayoutItem> item(column_->takeAt(0));
        item->widget()->hide();
        item->widget()->deleteLater();
    }
    following_ = true;
}

void MessageList::scrollToEnd() {
    following_ = true;
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
}

}  // namespace aura
