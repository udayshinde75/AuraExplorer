#include "aura/ui/AiPanel.h"

#include "aura/browser/Workspace.h"
#include "aura/ui/AgentView.h"
#include "aura/ui/ChatView.h"
#include "aura/ui/ConversationsDialog.h"
#include "aura/ui/Theme.h"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QPushButton>
#include <QStackedWidget>
#include <QToolButton>

namespace aura {

AiPanel::AiPanel(Workspace& workspace, ProviderCatalog& catalog, BackendProcess& backend, QWidget* parent)
    : QWidget(parent),
      workspace_(workspace),
      backend_(backend),
      pages_(new QStackedWidget(this)),
      chat_(new ChatView(workspace, catalog, this)),
      agent_(new AgentView(workspace, catalog, this)),
      chatButton_(new QPushButton(tr("Assistant"), this)),
      agentButton_(new QPushButton(tr("Agent"), this)) {
    setMinimumWidth(330);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* header = new QHBoxLayout;
    header->setContentsMargins(8, 7, 6, 5);
    header->setSpacing(2);
    auto* group = new QButtonGroup(this);
    for (QPushButton* button : {chatButton_, agentButton_}) {
        button->setProperty("segment", true);
        button->setCheckable(true);
        group->addButton(button);
        header->addWidget(button);
    }
    header->addStretch(1);
    const auto tool = [&](const QString& icon, const QString& tip, auto run) {
        auto* button = new QToolButton(this);
        button->setIcon(theme::icon(icon));
        button->setToolTip(tip);
        button->setAccessibleName(tip);
        connect(button, &QToolButton::clicked, this, run);
        header->addWidget(button);
        return button;
    };
    QToolButton* fresh = tool(QStringLiteral("plus"), tr("New conversation"), [this] {
        workspace_.assistant().newConversation();
        chat_->focusInput();
    });
    QToolButton* history =
        tool(QStringLiteral("history"), tr("Earlier conversations"), [this] { openHistory(); });
    tool(QStringLiteral("close"), tr("Close panel"), [this] { emit closeRequested(); });
    layout->addLayout(header);
    pages_->addWidget(chat_);
    pages_->addWidget(agent_);
    layout->addWidget(pages_, 1);

    connect(chatButton_, &QPushButton::toggled, this, [this, fresh, history](bool chat) {
        pages_->setCurrentWidget(chat ? static_cast<QWidget*>(chat_) : agent_);
        fresh->setVisible(chat);
        history->setVisible(chat);
    });
    chatButton_->setChecked(true);

    connect(chat_, &ChatView::settingsRequested, this, &AiPanel::settingsRequested);
    connect(chat_, &ChatView::documentRequested, this, &AiPanel::documentRequested);
    connect(chat_, &ChatView::linkRequested, this, &AiPanel::linkRequested);
    connect(chat_, &ChatView::retryBackendRequested, this, &AiPanel::retryBackendRequested);
    connect(agent_, &AgentView::settingsRequested, this, &AiPanel::settingsRequested);
    connect(agent_, &AgentView::documentRequested, this, &AiPanel::documentRequested);
    connect(agent_, &AgentView::linkRequested, this, &AiPanel::linkRequested);
    connect(agent_, &AgentView::retryBackendRequested, this, &AiPanel::retryBackendRequested);
    connect(agent_, &AgentView::attentionNeeded, this, &AiPanel::attentionNeeded);
    connect(&backend_, &BackendProcess::stateChanged, this, &AiPanel::updateBackend);
    updateBackend();
}

void AiPanel::showChat() {
    chatButton_->setChecked(true);
    chat_->focusInput();
}

void AiPanel::showAgent() {
    agentButton_->setChecked(true);
    agent_->focusInput();
}

void AiPanel::updateBackend() {
    QString reason;
    switch (backend_.state()) {
        case BackendProcess::State::Ready:
            break;
        case BackendProcess::State::Starting:
            reason = tr("The AI backend is starting.");
            break;
        case BackendProcess::State::Stopped:
            reason = tr("The AI backend is not running.");
            break;
        case BackendProcess::State::Failed:
            reason = backend_.problem();
            break;
    }
    chat_->setUnavailable(reason);
    agent_->setUnavailable(reason);
}

void AiPanel::openHistory() {
    ConversationsDialog dialog(workspace_.api(), this);
    if (dialog.exec() == QDialog::Accepted) workspace_.assistant().openConversation(dialog.chosen());
}

}  // namespace aura
