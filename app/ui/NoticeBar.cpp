#include "aura/ui/NoticeBar.h"

#include "aura/ui/Theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>

namespace aura {

namespace {
constexpr int kInformMs = 5000;
}

NoticeBar::NoticeBar(QWidget* parent) : QFrame(parent), label_(new QLabel(this)), buttons_(new QHBoxLayout) {
    setProperty("card", true);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 6, 8, 6);
    label_->setTextFormat(Qt::PlainText);
    label_->setWordWrap(true);
    layout->addWidget(label_, 1);
    layout->addLayout(buttons_);
    hide();
}

void NoticeBar::inform(const QString& text) {
    if (busy_) {
        queue_.append({nullptr, text, {}});
        return;
    }
    queue_.prepend({nullptr, text, {}});
    next();
}

void NoticeBar::ask(QObject* owner, const QString& text, const QList<Choice>& choices) {
    queue_.append({owner, text, choices});
    connect(owner, &QObject::destroyed, this, [this, owner] { withdraw(owner); });
    if (!busy_) next();
}

void NoticeBar::withdraw(QObject* owner) {
    if (owner == nullptr || queue_.isEmpty()) return;
    const bool showing = busy_ && queue_.first().owner == owner;
    queue_.removeIf([owner](const Notice& notice) { return notice.owner == owner; });
    if (showing) {
        busy_ = false;
        next();
    }
}

void NoticeBar::next() {
    ++shown_;
    while (const QLayoutItem* item = buttons_->takeAt(0)) {
        item->widget()->deleteLater();
        delete item;
    }
    if (queue_.isEmpty()) {
        busy_ = false;
        hide();
        return;
    }
    const Notice& notice = queue_.first();
    label_->setText(notice.text);
    if (notice.choices.isEmpty()) {
        busy_ = false;
        queue_.removeFirst();
        auto* close = new QToolButton(this);
        close->setIcon(theme::icon(QStringLiteral("close")));
        close->setAccessibleName(tr("Dismiss"));
        connect(close, &QToolButton::clicked, this, &NoticeBar::next);
        buttons_->addWidget(close);
        QTimer::singleShot(kInformMs, this, [this, shown = shown_] {
            if (shown == shown_) next();
        });
    } else {
        busy_ = true;
        for (int i = 0; i < notice.choices.size(); ++i) {
            auto* button = new QPushButton(notice.choices.at(i).label, this);
            connect(button, &QPushButton::clicked, this, [this, i] { choose(i); });
            buttons_->addWidget(button);
        }
    }
    show();
}

void NoticeBar::choose(int index) {
    const Notice notice = queue_.takeFirst();
    busy_ = false;
    next();
    if (const auto& run = notice.choices.at(index).run) run();
}

}  // namespace aura
