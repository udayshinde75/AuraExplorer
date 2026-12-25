#include "aura/ui/ActivityDialog.h"

#include "aura/browser/DownloadManager.h"
#include "aura/common/UrlUtils.h"

#include <QDesktopServices>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QTabWidget>
#include <QTreeWidget>

namespace aura {

ActivityDialog::ActivityDialog(BrowserContext& context, Page page, QWidget* parent)
    : QDialog(parent),
      context_(context),
      search_(new QLineEdit(this)),
      pages_(new QTabWidget(this)),
      remove_(new QPushButton(this)),
      clear_(new QPushButton(this)) {
    setWindowTitle(tr("History, bookmarks and downloads"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(760, 520);
    auto* layout = new QVBoxLayout(this);
    search_->setPlaceholderText(tr("Search titles and addresses"));
    search_->setClearButtonEnabled(true);
    layout->addWidget(search_);
    const auto add = [this](const QString& title, const QStringList& columns) {
        auto* tree = new QTreeWidget(pages_);
        tree->setHeaderLabels(columns);
        tree->setRootIsDecorated(false);
        tree->setUniformRowHeights(true);
        tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
        tree->header()->setStretchLastSection(false);
        tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
        tree->setColumnWidth(1, 240);
        connect(tree, &QTreeWidget::itemActivated, this,
                [this](const QTreeWidgetItem* item) { activate(*item); });
        pages_->addTab(tree, title);
    };
    add(tr("History"), {tr("Title"), tr("Address"), tr("Last visit")});
    add(tr("Bookmarks"), {tr("Title"), tr("Address"), tr("Added")});
    add(tr("Downloads"), {tr("File"), tr("From"), tr("State")});
    layout->addWidget(pages_, 1);
    auto* row = new QHBoxLayout;
    row->addWidget(remove_);
    row->addWidget(clear_);
    row->addStretch(1);
    auto* close = new QPushButton(tr("Close"), this);
    row->addWidget(close);
    layout->addLayout(row);

    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(search_, &QLineEdit::textChanged, this, &ActivityDialog::reload);
    connect(pages_, &QTabWidget::currentChanged, this, &ActivityDialog::reload);
    connect(remove_, &QPushButton::clicked, this, &ActivityDialog::removeSelected);
    connect(clear_, &QPushButton::clicked, this, &ActivityDialog::clearAll);
    const auto& stores = context_.stores();
    connect(&stores.history, &HistoryStore::changed, this, [this] {
        if (this->page() == Page::History) reload();
    });
    connect(&stores.bookmarks, &BookmarkStore::changed, this, [this] {
        if (this->page() == Page::Bookmarks) reload();
    });
    connect(&context_.downloads(), &DownloadManager::changed, this, [this] {
        if (this->page() == Page::Downloads) reload();
    });
    pages_->setCurrentIndex(int(page));
    reload();
}

void ActivityDialog::show(Page page) {
    pages_->setCurrentIndex(int(page));
    QDialog::show();
    raise();
    activateWindow();
}

QTreeWidget* ActivityDialog::list() const {
    return static_cast<QTreeWidget*>(pages_->currentWidget());
}

ActivityDialog::Page ActivityDialog::page() const {
    return Page(pages_->currentIndex());
}

void ActivityDialog::reload() {
    QTreeWidget* tree = list();
    tree->clear();
    const auto add = [tree](const QString& title, const QUrl& url, const QString& last, const QVariant& key) {
        const QString address = url::forDisplay(url);
        auto* item =
            new QTreeWidgetItem(tree, {title.isEmpty() ? address : title.simplified(), address, last});
        item->setToolTip(0, title);
        item->setToolTip(1, address.left(500));
        item->setData(0, Qt::UserRole, key);
    };
    const auto time = [](const QDateTime& when) {
        return QLocale().toString(when.toLocalTime(), QLocale::ShortFormat);
    };
    const auto& stores = context_.stores();
    const QString query = search_->text();
    switch (page()) {
        case Page::History:
            for (const HistoryEntry& entry : stores.history.search(query, 500))
                add(entry.title, entry.url, time(entry.lastVisit), entry.url);
            remove_->setText(tr("Remove"));
            clear_->setText(tr("Clear history…"));
            break;
        case Page::Bookmarks:
            for (const Bookmark& entry : stores.bookmarks.search(query))
                add(entry.title, entry.url, time(entry.createdAt), entry.url);
            remove_->setText(tr("Remove"));
            break;
        case Page::Downloads:
            for (const DownloadRecord& entry : stores.downloads.recent()) {
                const QString name = QFileInfo(entry.path).fileName();
                if (!name.contains(query, Qt::CaseInsensitive)) continue;
                const QString state = entry.state == QLatin1String("completed")     ? tr("%1, done")
                                      : entry.state == QLatin1String("in_progress") ? tr("%1, downloading")
                                      : entry.state == QLatin1String("cancelled")   ? tr("%1, cancelled")
                                                                                    : tr("%1, failed");
                add(name, entry.url, state.arg(QLocale().formattedDataSize(entry.bytes)), entry.id);
                tree->topLevelItem(tree->topLevelItemCount() - 1)->setData(0, Qt::UserRole + 1, entry.path);
            }
            remove_->setText(tr("Cancel download"));
            clear_->setText(tr("Clear finished"));
            break;
    }
    clear_->setVisible(page() != Page::Bookmarks);
}

void ActivityDialog::activate(const QTreeWidgetItem& item) {
    if (page() != Page::Downloads) {
        emit openRequested(item.data(0, Qt::UserRole).toUrl());
        return;
    }
    const QString path = item.data(0, Qt::UserRole + 1).toString();
    if (!QFileInfo::exists(path)) return;
    if (path.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive)) {
        emit openRequested(QUrl::fromLocalFile(path));
    } else {
        // Shows the folder. Running a downloaded file is left to the user and the system's own checks.
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
    }
}

void ActivityDialog::removeSelected() {
    QList<QVariant> keys;
    for (const QTreeWidgetItem* item : list()->selectedItems()) keys << item->data(0, Qt::UserRole);
    for (const QVariant& key : std::as_const(keys)) {
        switch (page()) {
            case Page::History:
                context_.stores().history.remove(key.toUrl());
                break;
            case Page::Bookmarks:
                context_.stores().bookmarks.remove(key.toUrl());
                break;
            case Page::Downloads:
                context_.downloads().cancel(key.toLongLong());
                break;
        }
    }
}

void ActivityDialog::clearAll() {
    if (page() == Page::Downloads) {
        context_.stores().downloads.clearFinished();
        reload();
        return;
    }
    if (QMessageBox::question(this, tr("Clear history"),
                              tr("Delete the whole history? This cannot be undone.")) == QMessageBox::Yes) {
        context_.stores().history.clear();
    }
}

}  // namespace aura
