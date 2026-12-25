#pragma once

#include "aura/ai/AssistantSession.h"

#include <QPointer>
#include <QWidget>

QT_BEGIN_NAMESPACE
class QLabel;
class QToolButton;
QT_END_NAMESPACE

namespace aura {

class AnswerView;
class ErrorCard;
class MessageList;
class PromptEdit;
class ProviderButton;
class ProviderCatalog;
class QuestionView;
class Workspace;

/// The conversation with the assistant about the current page, chosen tabs or the library.
class ChatView : public QWidget {
    Q_OBJECT
public:
    ChatView(Workspace& workspace, ProviderCatalog& catalog, QWidget* parent = nullptr);

    void focusInput();
    void ask(const QString& question);
    void summarize(const QString& style, const QString& label, bool selectionOnly = false);
    void compareTabs();
    void researchTabs();
    void savePage();
    void saveSelection();
    /// Tells the user why the assistant cannot answer at the moment; empty when it can.
    void setUnavailable(const QString& reason);

signals:
    void settingsRequested();
    void documentRequested(const QString& documentId);
    void linkRequested(const QUrl& url);
    void retryBackendRequested();

private:
    QWidget* createChips();
    QWidget* createInput();
    void submit();
    void showError(const ApiError& error);
    void showSource(const SourceRef& source);
    AnswerView* addAnswer();
    void loadConversation(const QJsonObject& conversation);
    void updateContext();
    void updateEmptyState();
    void showStatus(const QString& text);
    void run(std::function<void()> request);

    Workspace& workspace_;
    AssistantSession& session_;
    MessageList* messages_;
    QLabel* empty_;
    QLabel* status_;
    QLabel* contextLabel_;
    QToolButton* scope_;
    PromptEdit* input_;
    QToolButton* send_;
    ProviderButton* provider_;
    QPointer<QuestionView> question_;
    QPointer<AnswerView> answer_;
    QPointer<ErrorCard> error_;
    QString lastQuestion_;
    std::function<void()> repeat_;  // the last request, to run again after a PDF was imported
    QString unavailable_;
};

}  // namespace aura
