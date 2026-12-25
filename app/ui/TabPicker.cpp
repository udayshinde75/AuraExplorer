#include "aura/ui/TabPicker.h"

#include "aura/common/UrlUtils.h"
#include "aura/tabs/TabManager.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace aura {

TabPicker::TabPicker(TabManager& tabs, Purpose purpose, QWidget* parent)
    : QDialog(parent),
      purpose_(purpose),
      list_(new QListWidget(this)),
      text_(new QLineEdit(this)),
      buttons_(new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this)) {
    const bool compare = purpose == Purpose::Compare;
    setWindowTitle(compare ? tr("Compare tabs") : tr("Research across tabs"));
    resize(520, 420);
    auto* layout = new QVBoxLayout(this);
    auto* hint = new QLabel(tr("Choose the tabs to read. Only these are sent to the model."), this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    for (int i = 0; i < tabs.count(); ++i) {
        const Tab* tab = tabs.at(i);
        if (url::isInternal(tab->url())) continue;
        auto* item = new QListWidgetItem(
            tab->title() + QLatin1Char('\n') + url::forDisplay(tab->url()).left(120), list_);
        item->setData(Qt::UserRole, tab->id());
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        item->setCheckState(tab == tabs.current() ? Qt::Checked : Qt::Unchecked);
    }
    layout->addWidget(list_, 1);
    text_->setPlaceholderText(compare ? tr("What to look at, for example cost (optional)")
                                      : tr("Your question"));
    layout->addWidget(text_);
    buttons_->button(QDialogButtonBox::Ok)->setText(compare ? tr("Compare") : tr("Research"));
    buttons_->button(QDialogButtonBox::Ok)->setProperty("primary", true);
    layout->addWidget(buttons_);
    connect(buttons_, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(list_, &QListWidget::itemChanged, this, &TabPicker::validate);
    connect(text_, &QLineEdit::textChanged, this, &TabPicker::validate);
    validate();
}

QList<int> TabPicker::selected() const {
    QList<int> ids;
    for (int i = 0; i < list_->count(); ++i) {
        if (list_->item(i)->checkState() == Qt::Checked) ids << list_->item(i)->data(Qt::UserRole).toInt();
    }
    return ids;
}

QString TabPicker::text() const {
    return text_->text().trimmed();
}

void TabPicker::validate() {
    const qsizetype count = selected().size();
    const bool compare = purpose_ == Purpose::Compare;
    buttons_->button(QDialogButtonBox::Ok)
        ->setEnabled(count >= (compare ? 2 : 1) && count <= kMaxTabs && (compare || !text().isEmpty()));
}

}  // namespace aura
