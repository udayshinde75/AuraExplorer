#pragma once

#include "aura/ui/ActionRegistry.h"

#include <QMainWindow>
#include <QPointer>

QT_BEGIN_NAMESPACE
class QProgressBar;
class QSplitter;
class QStackedWidget;
class QToolButton;
class QWebEngineFullScreenRequest;
QT_END_NAMESPACE

namespace aura {

class ActivityDialog;
class AddressBar;
class AiPanel;
class BackendProcess;
class FindBar;
class LibraryDialog;
class NoticeBar;
class ProviderCatalog;
class Tab;
class TabStrip;
class Workspace;

/// Puts the parts of a window together and connects them. What a part does is decided in the part.
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(Workspace& workspace, ProviderCatalog& catalog, BackendProcess& backend,
               QWidget* parent = nullptr);
    ~MainWindow() override;

    AiPanel& panel() { return *panel_; }
    const ActionRegistry& actions() const { return actions_; }
    void setPanelVisible(bool visible);
    bool isPanelVisible() const;

signals:
    void newWindowRequested(bool isPrivate);
    void profilesRequested();
    void retryBackendRequested();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    QWidget* createStrip();
    QWidget* createToolbar();
    void createActions();
    void connectTab(Tab& tab);
    void showCurrent(Tab* tab);
    void updateToolbar();
    void toggleBookmark();
    void openPalette();
    void openActivity(int page);
    void openLibrary(const QString& documentId = {});
    void openSettings(int page);
    void openFile();
    void zoom(double step);
    void fullScreen(QWebEngineFullScreenRequest request);

    Workspace& workspace_;
    ProviderCatalog& catalog_;
    BackendProcess& backend_;
    ActionRegistry actions_;
    TabStrip* strip_;
    AddressBar* address_;
    QStackedWidget* views_;
    NoticeBar* notices_;
    FindBar* find_;
    QProgressBar* progress_;
    AiPanel* panel_;
    QSplitter* splitter_;
    QWidget* stripRow_ = nullptr;
    QWidget* toolbar_ = nullptr;
    QAction* back_ = nullptr;
    QAction* forward_ = nullptr;
    QAction* reload_ = nullptr;
    QAction* stop_ = nullptr;
    QAction* leaveFullScreen_ = nullptr;  // for a page that is full screen
    QToolButton* reloadButton_ = nullptr;
    QToolButton* panelButton_ = nullptr;
    QPointer<ActivityDialog> activity_;
    QPointer<LibraryDialog> library_;
    bool panelBeforeFullScreen_ = false;
};

}  // namespace aura
