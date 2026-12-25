#pragma once

#include "aura/browser/BrowserContext.h"

#include <QDialog>

QT_BEGIN_NAMESPACE
class QLineEdit;
class QPushButton;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;
QT_END_NAMESPACE

namespace aura {

/// History, bookmarks and downloads.
class ActivityDialog : public QDialog {
    Q_OBJECT
public:
    enum class Page { History, Bookmarks, Downloads };

    ActivityDialog(BrowserContext& context, Page page, QWidget* parent = nullptr);
    void show(Page page);
    using QDialog::show;

signals:
    void openRequested(const QUrl& url);

private:
    void reload();
    void removeSelected();
    void clearAll();
    void activate(const QTreeWidgetItem& item);
    QTreeWidget* list() const;
    Page page() const;

    BrowserContext& context_;
    QLineEdit* search_;
    QTabWidget* pages_;
    QPushButton* remove_;
    QPushButton* clear_;
};

}  // namespace aura
