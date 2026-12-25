#pragma once

#include <QWidget>

QT_BEGIN_NAMESPACE
class QLabel;
class QLineEdit;
QT_END_NAMESPACE

namespace aura {

class TabManager;

/// Finds text on the current page.
class FindBar : public QWidget {
    Q_OBJECT
public:
    explicit FindBar(TabManager& tabs, QWidget* parent = nullptr);
    void open();
    void dismiss();

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void find(bool backwards);

    TabManager& tabs_;
    QLineEdit* text_;
    QLabel* result_;
};

}  // namespace aura
