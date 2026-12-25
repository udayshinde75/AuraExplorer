#pragma once

#include <QStringList>
#include <QWebEnginePage>

#include <functional>

namespace aura {

class SiteGuard;

/// A page with AURA's rules. Agent pages are restricted further: they may not leave the public web, open
/// dialogs or file pickers, or get any permission.
///
/// A dangerous site is not opened. The user gets a warning page with a way to open it anyway, an agent page
/// only a refusal.
class WebPage : public QWebEnginePage {
    Q_OBJECT
public:
    WebPage(QWebEngineProfile* profile, bool agent, QObject* parent = nullptr);

    bool isAgent() const { return agent_; }
    void setSiteGuard(SiteGuard* guard) { guard_ = guard; }
    void setAllowedPrivateHosts(const QStringList& hosts) { allowedPrivateHosts_ = hosts; }

    /// Creates the page for a new tab or window that this page asks for.
    std::function<QWebEnginePage*(WebWindowType)> openWindow;

signals:
    void navigationBlocked(const QUrl& url, const QString& reason);
    /// `answer` must be called exactly once, now or later.
    void permissionAsked(const QUrl& origin, const QString& what, std::function<void(bool)> answer);

protected:
    bool acceptNavigationRequest(const QUrl& url, NavigationType type, bool isMainFrame) override;
    QWebEnginePage* createWindow(WebWindowType type) override;
    void javaScriptAlert(const QUrl& origin, const QString& message) override;
    bool javaScriptConfirm(const QUrl& origin, const QString& message) override;
    bool javaScriptPrompt(const QUrl& origin, const QString& message, const QString& preset,
                          QString* result) override;
    QStringList chooseFiles(FileSelectionMode mode, const QStringList& old,
                            const QStringList& types) override;
    void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel level, const QString& message, int line,
                                  const QString& source) override;

private:
    void handlePermissions();
    /// True if a dangerous site was stopped here.
    bool stopDangerous(const QUrl& target, NavigationType type, bool isMainFrame);

    bool agent_;
    SiteGuard* guard_ = nullptr;
    QStringList allowedPrivateHosts_;
};

}  // namespace aura
