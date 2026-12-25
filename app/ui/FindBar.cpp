#include "aura/ui/FindBar.h"

#include "aura/tabs/TabManager.h"
#include "aura/ui/Theme.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QToolButton>
#include <QWebEngineFindTextResult>

namespace aura {

FindBar::FindBar(TabManager& tabs, QWidget* parent)
    : QWidget(parent), tabs_(tabs), text_(new QLineEdit(this)), result_(new QLabel(this)) {
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 6, 10, 6);
    text_->setPlaceholderText(tr("Find on this page"));
    text_->setAccessibleName(text_->placeholderText());
    text_->setMaximumWidth(320);
    result_->setProperty("role", "small");
    layout->addWidget(text_, 1);
    layout->addWidget(result_);
    const auto button = [&](const QString& icon, const QString& tip, auto run) {
        auto* tool = new QToolButton(this);
        tool->setIcon(theme::icon(icon));
        tool->setToolTip(tip);
        tool->setAccessibleName(tip);
        connect(tool, &QToolButton::clicked, this, run);
        layout->addWidget(tool);
    };
    button(QStringLiteral("back"), tr("Previous match"), [this] { find(true); });
    button(QStringLiteral("forward"), tr("Next match"), [this] { find(false); });
    layout->addStretch(1);
    button(QStringLiteral("close"), tr("Close"), [this] { dismiss(); });
    connect(text_, &QLineEdit::textChanged, this, [this] { find(false); });
    connect(&tabs_, &TabManager::currentChanged, this, [this] {
        if (isVisible()) hide();
    });
    hide();
}

void FindBar::open() {
    show();
    text_->setFocus();
    text_->selectAll();
}

void FindBar::dismiss() {
    hide();
    if (const Tab* tab = tabs_.current()) {
        tab->page()->findText({});
        tab->view()->setFocus();
    }
}

void FindBar::find(bool backwards) {
    const Tab* tab = tabs_.current();
    if (tab == nullptr) return;
    tab->page()->findText(
        text_->text(), backwards ? QWebEnginePage::FindBackward : QWebEnginePage::FindFlags(),
        [bar = QPointer(this)](const QWebEngineFindTextResult& found) {
            if (!bar) return;
            const int count = found.numberOfMatches();
            bar->result_->setText(bar->text_->text().isEmpty() ? QString()
                                  : count == 0                 ? tr("No matches")
                                               : tr("%1 of %2").arg(found.activeMatch()).arg(count));
        });
}

void FindBar::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        dismiss();
    } else if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        find(event->modifiers().testFlag(Qt::ShiftModifier));
    } else {
        QWidget::keyPressEvent(event);
    }
}

}  // namespace aura
