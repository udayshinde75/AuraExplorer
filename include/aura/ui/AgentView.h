#pragma once

#include "aura/agent/AgentRunner.h"

#include <QElapsedTimer>
#include <QPointer>
#include <QWidget>

QT_BEGIN_NAMESPACE
class QCheckBox;
class QLabel;
class QTimer;
class QToolButton;
QT_END_NAMESPACE

namespace aura {

class ErrorCard;
class MessageList;
class PromptEdit;
class ProviderButton;
class ProviderCatalog;
class Workspace;

/// Gives the agent a task and shows everything it does: the plan, every step, and each question it has.
class AgentView : public QWidget {
    Q_OBJECT
public:
    AgentView(Workspace& workspace, ProviderCatalog& catalog, QWidget* parent = nullptr);

    void focusInput();
    void setUnavailable(const QString& reason);

    /// One line that tells the user exactly what an action does. For links, the real target.
    static QString describe(const AgentAction& action);

signals:
    void settingsRequested();
    void linkRequested(const QUrl& url);
    void documentRequested(const QString& documentId);
    void retryBackendRequested();
    void attentionNeeded();

private:
    void start();
    void showPlan(const AgentTurn& turn);
    void showApproval(const AgentAction& action, const QString& reason);
    void showResult(const AgentTurn& turn);
    void showFailure(const ApiError& error);
    void updatePhase(AgentRunner::Phase phase);
    void showWaitingTime();
    QLabel* addLine(const QString& text);

    Workspace& workspace_;
    AgentRunner& runner_;
    MessageList* log_;
    QLabel* empty_;
    QLabel* status_;
    QTimer* clock_;
    QElapsedTimer phaseTime_;
    QString phaseText_;
    QCheckBox* useTab_;
    PromptEdit* input_;
    QToolButton* send_;
    QPointer<QLabel> currentLine_;
    QPointer<ErrorCard> error_;
    QPointer<QWidget> question_;
    QString instruction_;
    QString unavailable_;
};

}  // namespace aura
