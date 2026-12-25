#pragma once

#include "aura/ai/ApiClient.h"

#include <QDialog>

QT_BEGIN_NAMESPACE
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
QT_END_NAMESPACE

namespace aura {

/// Saved conversations: find, open, delete.
class ConversationsDialog : public QDialog {
    Q_OBJECT
public:
    explicit ConversationsDialog(ApiClient& api, QWidget* parent = nullptr);
    QString chosen() const;

private:
    void load();
    void removeSelected();

    ApiClient& api_;
    QLineEdit* search_;
    QListWidget* list_;
    QLabel* note_;
    QPushButton* open_;
    QPushButton* delete_;
    int generation_ = 0;
};

}  // namespace aura
