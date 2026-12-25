#pragma once

#include "aura/browser/BrowserContext.h"

#include <QLineEdit>
#include <QStandardItemModel>

namespace aura {

/// Address and search field with suggestions from bookmarks and history.
class AddressBar : public QLineEdit {
    Q_OBJECT
public:
    explicit AddressBar(BrowserContext& context, QWidget* parent = nullptr);

    /// Shows where the tab is. Text that the user is typing is left alone.
    void showUrl(const QUrl& url);
    /// Discards what was typed, for example when another tab is shown.
    void reset(const QUrl& url);

signals:
    void submitted(const QString& text);
    void bookmarkToggled();
    void dismissed();

protected:
    void focusInEvent(QFocusEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void suggest(const QString& text);
    void updateMarks();

    BrowserContext& context_;
    QStandardItemModel suggestions_;
    QAction* security_;
    QAction* star_;
    QUrl url_;
    bool edited_ = false;
    bool selectOnRelease_ = false;
};

}  // namespace aura
