#include "aura/ui/ConversationsDialog.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QTimer>

namespace aura {

ConversationsDialog::ConversationsDialog(ApiClient& api, QWidget* parent)
    : QDialog(parent),
      api_(api),
      search_(new QLineEdit(this)),
      list_(new QListWidget(this)),
      note_(new QLabel(this)),
      open_(new QPushButton(tr("Open"), this)),
      delete_(new QPushButton(tr("Delete"), this)) {
    setWindowTitle(tr("Conversations"));
    resize(520, 480);
    auto* layout = new QVBoxLayout(this);
    search_->setPlaceholderText(tr("Search conversations"));
    search_->setClearButtonEnabled(true);
    note_->setProperty("role", "dim");
    note_->setTextFormat(Qt::PlainText);
    note_->setWordWrap(true);
    layout->addWidget(search_);
    layout->addWidget(list_, 1);
    layout->addWidget(note_);
    auto* row = new QHBoxLayout;
    row->addWidget(delete_);
    row->addStretch(1);
    row->addWidget(open_);
    layout->addLayout(row);
    open_->setProperty("primary", true);
    open_->setDefault(true);

    auto* delay = new QTimer(this);
    delay->setSingleShot(true);
    delay->setInterval(200);
    connect(search_, &QLineEdit::textChanged, delay, qOverload<>(&QTimer::start));
    connect(delay, &QTimer::timeout, this, &ConversationsDialog::load);
    connect(list_, &QListWidget::itemActivated, this, &QDialog::accept);
    connect(list_, &QListWidget::itemSelectionChanged, this, [this] {
        const bool any = !list_->selectedItems().isEmpty();
        open_->setEnabled(any);
        delete_->setEnabled(any);
    });
    connect(open_, &QPushButton::clicked, this, &QDialog::accept);
    connect(delete_, &QPushButton::clicked, this, &ConversationsDialog::removeSelected);
    open_->setEnabled(false);
    delete_->setEnabled(false);
    load();
}

QString ConversationsDialog::chosen() const {
    const auto items = list_->selectedItems();
    return items.isEmpty() ? QString() : items.first()->data(Qt::UserRole).toString();
}

void ConversationsDialog::load() {
    const QString path = QStringLiteral("conversations?limit=200&query=") +
                         QString::fromLatin1(QUrl::toPercentEncoding(search_->text().trimmed().left(500)));
    api_.get(path, this, [this, generation = ++generation_](const Expected<QJsonDocument>& reply) {
        if (generation != generation_) return;
        list_->clear();
        if (const auto* error = std::get_if<ApiError>(&reply)) {
            note_->setText(error->message);
            return;
        }
        const QJsonArray items = std::get<QJsonDocument>(reply).array();
        for (const QJsonValue& value : items) {
            const QJsonObject entry = value.toObject();
            const QDateTime when =
                QDateTime::fromString(entry.value(QStringLiteral("updated_at")).toString(), Qt::ISODate);
            auto* item = new QListWidgetItem(
                entry.value(QStringLiteral("title")).toString().simplified() + QLatin1Char('\n') +
                    QStringList{QLocale().toString(when.toLocalTime(), QLocale::ShortFormat),
                                entry.value(QStringLiteral("page_title")).toString().simplified()}
                        .join(QStringLiteral("  ")),
                list_);
            item->setData(Qt::UserRole, entry.value(QStringLiteral("id")).toString());
        }
        note_->setText(items.isEmpty()
                           ? (search_->text().isEmpty() ? tr("There are no saved conversations yet.")
                                                        : tr("Nothing found."))
                           : QString());
    });
}

void ConversationsDialog::removeSelected() {
    const QString id = chosen();
    if (id.isEmpty()) return;
    api_.remove(QStringLiteral("conversations/") + id, this, [this](const Expected<QJsonDocument>& reply) {
        if (const auto* error = std::get_if<ApiError>(&reply)) {
            note_->setText(error->message);
        } else {
            load();
        }
    });
}

}  // namespace aura
