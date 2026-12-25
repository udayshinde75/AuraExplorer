#pragma once

#include <QDialog>

QT_BEGIN_NAMESPACE
class QDialogButtonBox;
class QLineEdit;
class QListWidget;
QT_END_NAMESPACE

namespace aura {

class TabManager;

/// The user chooses which tabs may be read. Only the current tab is preselected; "select all" does not exist
/// on purpose.
class TabPicker : public QDialog {
    Q_OBJECT
public:
    enum class Purpose { Compare, Research };
    static constexpr int kMaxTabs = 12;

    TabPicker(TabManager& tabs, Purpose purpose, QWidget* parent = nullptr);

    QList<int> selected() const;
    QString text() const;

private:
    void validate();

    Purpose purpose_;
    QListWidget* list_;
    QLineEdit* text_;
    QDialogButtonBox* buttons_;
};

}  // namespace aura
