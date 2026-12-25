#pragma once

#include <QDialog>
#include <QHash>
#include <QUrl>

QT_BEGIN_NAMESPACE
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
QT_END_NAMESPACE

namespace aura {

class MarkdownView;
class Workspace;

/// The knowledge library: search, read, import PDFs, open the original, delete.
class LibraryDialog : public QDialog {
    Q_OBJECT
public:
    explicit LibraryDialog(Workspace& workspace, QWidget* parent = nullptr);
    void showDocument(const QString& id);

signals:
    void openRequested(const QUrl& url);

private:
    void load();
    void importPdfs();
    void importNext();
    void removeSelected();
    QString currentId() const;

    Workspace& workspace_;
    QLineEdit* search_;
    QComboBox* kind_;
    QComboBox* field_;
    QCheckBox* meaning_;
    QListWidget* list_;
    QLabel* title_;
    QLabel* details_;
    QStackedWidget* preview_;
    QPlainTextEdit* text_;
    MarkdownView* answer_;
    QHash<QString, QUrl> sources_;  ///< of the shown answer, by citation number
    QLabel* note_;
    QPushButton* open_;
    QPushButton* delete_;
    QPushButton* import_;
    QStringList importing_;
    QUrl original_;
    QString shownId_;
    int generation_ = 0;
};

}  // namespace aura
