#pragma once

#include <QDialog>
#include <QList>

QT_BEGIN_NAMESPACE
class QAction;
class QLineEdit;
class QListWidget;
QT_END_NAMESPACE

namespace aura {

class TabManager;

/// Everything the browser can do, plus the open tabs, behind one search field. Text that matches nothing can
/// be asked as a question.
class CommandPalette : public QDialog {
    Q_OBJECT
public:
    CommandPalette(const QList<QAction*>& actions, TabManager& tabs, QWidget* parent);

    /// Words match in any order and may be abbreviated from the front: "cl ta" finds "Close tab".
    static bool matches(const QString& text, const QString& query);

signals:
    void questionAsked(const QString& text);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void fill();
    void run();

    QList<QAction*> actions_;
    TabManager& tabs_;
    QLineEdit* search_;
    QListWidget* list_;
};

}  // namespace aura
