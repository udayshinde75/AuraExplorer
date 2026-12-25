#pragma once

#include "aura/agent/AgentRunner.h"
#include "aura/ai/ApiClient.h"
#include "aura/ai/AssistantSession.h"
#include "aura/browser/BrowserContext.h"
#include "aura/browser/BrowserController.h"
#include "aura/navigation/NavigationController.h"
#include "aura/tabs/TabManager.h"

#include <QObject>

namespace aura {

/// Everything behind one window: tabs, navigation, assistant and agent. No widgets of its own, so the whole
/// thing can be driven by tests.
class Workspace : public QObject {
    Q_OBJECT
public:
    Workspace(BrowserContext& context, ApiClient& api, QObject* parent = nullptr);

    BrowserContext& context() const { return context_; }
    SettingsManager& settings() const { return context_.stores().settings; }
    ApiClient& api() const { return api_; }
    TabManager& tabs() { return tabs_; }
    NavigationController& navigation() { return navigation_; }
    AssistantSession& assistant() { return assistant_; }
    AgentRunner& agent() { return agent_; }

    /// Starts planning a task. With `useCurrentTab` the user hands the current tab over for this task.
    void startAgent(const QString& instruction, bool useCurrentTab);

    /// Shows where a statement comes from: the page (scrolled to the passage) or the PDF page. False if the
    /// source has no address, as is the case for saved answers.
    bool showSource(const SourceRef& source);

private:
    void fillStartPage(Tab& tab);

    BrowserContext& context_;
    ApiClient& api_;
    TabManager tabs_;
    NavigationController navigation_;
    AssistantSession assistant_;
    BrowserController controller_;
    AgentRunner agent_;
};

}  // namespace aura
