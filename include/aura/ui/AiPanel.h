#pragma once

#include "aura/ai/BackendProcess.h"

#include <QWidget>

QT_BEGIN_NAMESPACE
class QPushButton;
class QStackedWidget;
QT_END_NAMESPACE

namespace aura {

class AgentView;
class ChatView;
class ProviderCatalog;
class Workspace;

/// The panel to the right of the page: the assistant and the agent.
class AiPanel : public QWidget {
    Q_OBJECT
public:
    AiPanel(Workspace& workspace, ProviderCatalog& catalog, BackendProcess& backend,
            QWidget* parent = nullptr);

    ChatView& chat() { return *chat_; }
    AgentView& agent() { return *agent_; }
    void showChat();
    void showAgent();

signals:
    void settingsRequested();
    void documentRequested(const QString& documentId);
    void linkRequested(const QUrl& url);
    void retryBackendRequested();
    void closeRequested();
    /// The agent waits for an answer.
    void attentionNeeded();

private:
    void updateBackend();
    void openHistory();

    Workspace& workspace_;
    BackendProcess& backend_;
    QStackedWidget* pages_;
    ChatView* chat_;
    AgentView* agent_;
    QPushButton* chatButton_;
    QPushButton* agentButton_;
};

}  // namespace aura
