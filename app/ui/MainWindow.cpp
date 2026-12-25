#include "aura/ui/MainWindow.h"

#include "aura/browser/DownloadManager.h"
#include "aura/browser/Workspace.h"
#include "aura/common/Text.h"
#include "aura/common/UrlUtils.h"
#include "aura/ui/ActivityDialog.h"
#include "aura/ui/AddressBar.h"
#include "aura/ui/AgentView.h"
#include "aura/ui/AiPanel.h"
#include "aura/ui/ChatView.h"
#include "aura/ui/CommandPalette.h"
#include "aura/ui/FindBar.h"
#include "aura/ui/LibraryDialog.h"
#include "aura/ui/NoticeBar.h"
#include "aura/ui/PagePrompts.h"
#include "aura/ui/SettingsDialog.h"
#include "aura/ui/TabStrip.h"
#include "aura/ui/Theme.h"

#include <QApplication>
#include <QCloseEvent>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressBar>
#include <QSplitter>
#include <QStackedWidget>
#include <QToolButton>
#include <QWebEngineFullScreenRequest>

#include <algorithm>

namespace aura {

namespace {

QToolButton* buttonFor(QAction* action, QWidget* parent) {
    auto* button = new QToolButton(parent);
    button->setDefaultAction(action);
    button->setIconSize({18, 18});
    const QString keys = action->shortcut().toString(QKeySequence::NativeText);
    button->setToolTip(keys.isEmpty() ? action->text() : QStringLiteral("%1  %2").arg(action->text(), keys));
    button->setAccessibleName(action->text());
    return button;
}

}  // namespace

MainWindow::MainWindow(Workspace& workspace, ProviderCatalog& catalog, BackendProcess& backend,
                       QWidget* parent)
    : QMainWindow(parent),
      workspace_(workspace),
      catalog_(catalog),
      backend_(backend),
      actions_(*this),
      strip_(new TabStrip(workspace.tabs(), this)),
      address_(new AddressBar(workspace.context(), this)),
      views_(new QStackedWidget(this)),
      notices_(new NoticeBar(this)),
      find_(new FindBar(workspace.tabs(), this)),
      progress_(new QProgressBar(this)),
      panel_(new AiPanel(workspace, catalog, backend, this)),
      splitter_(new QSplitter(this)) {
    setMinimumSize(640, 420);
    resize(1280, 820);
    createActions();

    auto* central = new QWidget(this);
    auto* layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    stripRow_ = createStrip();
    toolbar_ = createToolbar();
    layout->addWidget(stripRow_);
    layout->addWidget(toolbar_);
    progress_->setObjectName(QStringLiteral("loadBar"));
    progress_->setTextVisible(false);
    progress_->setFixedHeight(2);
    layout->addWidget(progress_);

    auto* pages = new QWidget(splitter_);
    auto* pagesLayout = new QVBoxLayout(pages);
    pagesLayout->setContentsMargins(0, 0, 0, 0);
    pagesLayout->setSpacing(0);
    pagesLayout->addWidget(notices_);
    pagesLayout->addWidget(views_, 1);
    pagesLayout->addWidget(find_);
    splitter_->addWidget(pages);
    splitter_->addWidget(panel_);
    splitter_->setStretchFactor(0, 1);
    splitter_->setStretchFactor(1, 0);
    splitter_->setCollapsible(0, false);
    splitter_->setSizes({880, 400});
    layout->addWidget(splitter_, 1);
    setCentralWidget(central);
#ifdef Q_OS_MACOS
    actions_.fill(*menuBar());
#else
    menuBar()->hide();
#endif

    TabManager& tabs = workspace_.tabs();
    connect(&tabs, &TabManager::tabInserted, this, [this](int, Tab* tab) { connectTab(*tab); });
    connect(&tabs, &TabManager::tabRemoved, this,
            [this](int, Tab* tab) { views_->removeWidget(tab->view()); });
    connect(&tabs, &TabManager::currentChanged, this, &MainWindow::showCurrent);
    connect(&tabs, &TabManager::allClosed, this, &QWidget::close);
    connect(&workspace_.navigation(), &NavigationController::stateChanged, this, &MainWindow::updateToolbar);
    connect(address_, &AddressBar::submitted, this, [this](const QString& text) {
        workspace_.navigation().go(text);
        if (const Tab* tab = workspace_.tabs().current()) tab->view()->setFocus();
    });
    connect(address_, &AddressBar::dismissed, this, [this] {
        if (const Tab* tab = workspace_.tabs().current()) tab->view()->setFocus();
    });
    connect(address_, &AddressBar::bookmarkToggled, this, &MainWindow::toggleBookmark);

    DownloadManager& downloads = workspace_.context().downloads();
    connect(&downloads, &DownloadManager::started, notices_,
            [this](const QString& name) { notices_->inform(tr("Downloading %1").arg(name)); });
    connect(&downloads, &DownloadManager::finished, notices_, [this](const QString& path, bool ok) {
        const QString name = QFileInfo(path).fileName();
        notices_->inform(ok ? tr("Downloaded %1").arg(name)
                            : tr("The download of %1 did not finish.").arg(name));
    });

    connect(&downloads, &DownloadManager::refused, notices_, [this](const QString& host) {
        notices_->inform(tr("Stopped a download from %1: the site may be dangerous.").arg(host));
    });

    connect(panel_, &AiPanel::closeRequested, this, [this] { setPanelVisible(false); });
    connect(panel_, &AiPanel::settingsRequested, this,
            [this] { openSettings(int(SettingsDialog::Page::Ai)); });
    connect(panel_, &AiPanel::documentRequested, this, [this](const QString& id) { openLibrary(id); });
    connect(panel_, &AiPanel::linkRequested, this, [this](const QUrl& url) {
        if (url::isWeb(url)) workspace_.tabs().open(url);  // links come from a model: web addresses only
    });
    connect(panel_, &AiPanel::retryBackendRequested, this, &MainWindow::retryBackendRequested);
    connect(panel_, &AiPanel::attentionNeeded, this, [this] {
        setPanelVisible(true);
        QApplication::alert(this);
    });
}

MainWindow::~MainWindow() {
    // The views belong to the tabs, not to this window.
    while (views_->count() > 0) {
        QWidget* view = views_->widget(0);
        views_->removeWidget(view);
        view->setParent(nullptr);
    }
}

// ---- construction ----------------------------------------------------------------------------------------

void MainWindow::createActions() {
    TabManager& tabs = workspace_.tabs();
    NavigationController& navigation = workspace_.navigation();
    const auto key = [](const char* text) { return QKeySequence(QString::fromLatin1(text)); };
#ifdef Q_OS_MACOS
    const QList<QKeySequence> next{key("Meta+Tab"), key("Ctrl+Shift+]"), key("Ctrl+Alt+Right")};
    const QList<QKeySequence> previous{key("Meta+Shift+Tab"), key("Ctrl+Shift+["), key("Ctrl+Alt+Left")};
    const QList<QKeySequence> historyKeys{key("Ctrl+Y")};  // Command+H hides the application
    const QList<QKeySequence> backKeys{key("Ctrl+[")};
    const QList<QKeySequence> forwardKeys{key("Ctrl+]")};
#else
    const QList<QKeySequence> next{key("Ctrl+Tab"), key("Ctrl+PgDown")};
    const QList<QKeySequence> previous{key("Ctrl+Shift+Tab"), key("Ctrl+PgUp")};
    const QList<QKeySequence> historyKeys{key("Ctrl+H")};
    const QList<QKeySequence> backKeys{key("Alt+Left")};
    const QList<QKeySequence> forwardKeys{key("Alt+Right")};
#endif
    const QString file = tr("&File");
    actions_.add(
        file, tr("New tab"), {key("Ctrl+T")},
        [this, &tabs] {
            tabs.open();
            address_->setFocus(Qt::ShortcutFocusReason);
        },
        QStringLiteral("plus"));
    actions_.add(file, tr("New private window"), {key("Ctrl+Shift+N")},
                 [this] { emit newWindowRequested(true); });
    actions_.add(file, tr("Open file…"), {key("Ctrl+O")}, [this] { openFile(); });
    actions_.add(file, tr("Duplicate tab"), {}, [&tabs] { tabs.duplicate(tabs.currentIndex()); });
    actions_.add(file, tr("Close tab"), {key("Ctrl+W")}, [&tabs] { tabs.close(tabs.currentIndex()); });
    actions_.add(file, tr("Reopen closed tab"), {key("Ctrl+Shift+T")}, [&tabs] { tabs.reopenClosed(); });
    actions_.add(file, tr("Switch profile…"), {}, [this] { emit profilesRequested(); });
    actions_
        .add(
            file, tr("Settings…"), {QKeySequence::Preferences, key("Ctrl+,")}, [this] { openSettings(0); },
            QStringLiteral("settings"))
        ->setMenuRole(QAction::PreferencesRole);
    actions_.add(file, tr("Quit AURA"), {QKeySequence::Quit}, [] { QApplication::closeAllWindows(); })
        ->setMenuRole(QAction::QuitRole);

    const QString view = tr("&View");
    actions_.add(
        view, tr("Go to address"), {key("Ctrl+L")}, [this] { address_->setFocus(Qt::ShortcutFocusReason); },
        QStringLiteral("search"));
    back_ = actions_.add(
        view, tr("Back"), backKeys, [&navigation] { navigation.back(); }, QStringLiteral("back"));
    forward_ = actions_.add(
        view, tr("Forward"), forwardKeys, [&navigation] { navigation.forward(); }, QStringLiteral("forward"));
    reload_ = actions_.add(
        view, tr("Reload"), {key("Ctrl+R"), key("F5")}, [&navigation] { navigation.reload(); },
        QStringLiteral("reload"));
    actions_.add(view, tr("Reload without cache"), {key("Ctrl+Shift+R")},
                 [&navigation] { navigation.reload(true); });
    stop_ = actions_.add(
        view, tr("Stop loading"), {key("Ctrl+.")}, [&navigation] { navigation.stop(); },
        QStringLiteral("stop"));
    actions_.add(
        view, tr("Home page"), {key("Ctrl+Shift+H")}, [&navigation] { navigation.home(); },
        QStringLiteral("home"));
    actions_.add(view, tr("Find on this page"), {key("Ctrl+F")}, [this] { find_->open(); });
    actions_.add(view, tr("Larger"), {key("Ctrl++"), key("Ctrl+=")}, [this] { zoom(0.1); });
    actions_.add(view, tr("Smaller"), {key("Ctrl+-")}, [this] { zoom(-0.1); });
    actions_.add(view, tr("Normal size"), {key("Ctrl+0")}, [this] { zoom(0); });
    actions_.add(view, tr("Full screen"), {QKeySequence::FullScreen},
                 [this] { isFullScreen() ? showNormal() : showFullScreen(); });
    actions_.add(view, tr("Next tab"), next, [&tabs] { tabs.activateNext(); });
    actions_.add(view, tr("Previous tab"), previous, [&tabs] { tabs.activatePrevious(); });

    const QString library = tr("&Library");
    actions_.add(
        library, tr("Bookmark this page"), {key("Ctrl+D")}, [this] { toggleBookmark(); },
        QStringLiteral("star"));
    actions_.add(library, tr("Bookmarks"), {key("Ctrl+Shift+B")},
                 [this] { openActivity(int(ActivityDialog::Page::Bookmarks)); });
    actions_.add(
        library, tr("History"), historyKeys, [this] { openActivity(int(ActivityDialog::Page::History)); },
        QStringLiteral("history"));
    actions_.add(
        library, tr("Downloads"), {key("Ctrl+Shift+J")},
        [this] { openActivity(int(ActivityDialog::Page::Downloads)); }, QStringLiteral("download"));
    actions_.add(
        library, tr("Open library"), {key("Ctrl+Shift+L")}, [this] { openLibrary(); },
        QStringLiteral("library"));
    const auto chat = [this](auto run) {
        return [this, run] {
            setPanelVisible(true);
            panel_->showChat();
            run(panel_->chat());
        };
    };
    actions_.add(library, tr("Save page to library"), {key("Ctrl+Shift+S")},
                 chat([](ChatView& c) { c.savePage(); }), QStringLiteral("save"));

    const QString ai = tr("&AI");
    actions_.add(
        ai, tr("Command palette"), {key("Ctrl+K")}, [this] { openPalette(); }, QStringLiteral("aura"));
    actions_.add(
        ai, tr("Show or hide the AI panel"), {key("Ctrl+E")},
        [this] {
            setPanelVisible(!isPanelVisible());
            if (isPanelVisible()) panel_->chat().focusInput();
        },
        QStringLiteral("panel"));
    actions_.add(ai, tr("Summarize this page"), {key("Ctrl+Shift+U")},
                 chat([](ChatView& c) { c.summarize(QStringLiteral("short"), tr("Summarize this page")); }));
    actions_.add(ai, tr("Key points of this page"), {}, chat([](ChatView& c) {
                     c.summarize(QStringLiteral("key_points"), tr("Key points of this page"));
                 }));
    actions_.add(ai, tr("Explain the selected text"), {key("Ctrl+Shift+X")}, chat([](ChatView& c) {
                     c.summarize(QStringLiteral("explain"), tr("Explain the selected text"), true);
                 }));
    actions_.add(ai, tr("Compare tabs…"), {}, chat([](ChatView& c) { c.compareTabs(); }));
    actions_.add(ai, tr("Research across tabs…"), {}, chat([](ChatView& c) { c.researchTabs(); }));
    actions_.add(ai, tr("New conversation"), {}, chat([this](ChatView& c) {
                     workspace_.assistant().newConversation();
                     c.focusInput();
                 }));
    actions_.add(
        ai, tr("Give the agent a task"), {key("Ctrl+Shift+G")},
        [this] {
            setPanelVisible(true);
            panel_->showAgent();
        },
        QStringLiteral("agent"));

    leaveFullScreen_ = new QAction(this);
    leaveFullScreen_->setShortcut(Qt::Key_Escape);
    leaveFullScreen_->setEnabled(false);
    connect(leaveFullScreen_, &QAction::triggered, this, [&tabs] {
        if (const Tab* tab = tabs.current()) tab->page()->triggerAction(QWebEnginePage::ExitFullScreen);
    });
    addAction(leaveFullScreen_);

    for (int i = 1; i <= 9; ++i) {
        // Not in the menus: nine entries nobody reads. 9 is the last tab, as in other browsers.
        auto* action = new QAction(this);
        action->setShortcut(QKeySequence(Qt::CTRL | Qt::Key(Qt::Key_0 + i)));
        connect(action, &QAction::triggered, this,
                [&tabs, i] { tabs.activate(i == 9 ? tabs.count() - 1 : i - 1); });
        addAction(action);
    }
}

QWidget* MainWindow::createStrip() {
    auto* row = new QWidget(this);
    row->setObjectName(QStringLiteral("stripRow"));
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(4, 0, 8, 0);
    layout->setSpacing(4);
    layout->addWidget(strip_);
    layout->addWidget(buttonFor(actions_.all().constFirst(), row));
    layout->addStretch(1);
    if (workspace_.context().isPrivate()) {
        auto* label = new QLabel(tr("Private"), row);
        label->setProperty("role", "small");
        label->setToolTip(tr("Nothing from this window is kept once it is closed."));
        layout->addWidget(label);
    }
    return row;
}

QWidget* MainWindow::createToolbar() {
    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("toolbar"));
    bar->setAttribute(Qt::WA_StyledBackground);
    auto* layout = new QHBoxLayout(bar);
    layout->setContentsMargins(8, 5, 8, 5);
    layout->setSpacing(3);
    const auto find = [this](const QString& text) {
        const auto all = actions_.all();
        return *std::find_if(all.begin(), all.end(),
                             [&](const QAction* action) { return action->text() == text; });
    };
    layout->addWidget(buttonFor(back_, bar));
    layout->addWidget(buttonFor(forward_, bar));
    reloadButton_ = buttonFor(reload_, bar);
    layout->addWidget(reloadButton_);
    layout->addWidget(address_, 1);
    layout->addWidget(buttonFor(find(tr("Downloads")), bar));
    layout->addWidget(buttonFor(find(tr("Open library")), bar));
    panelButton_ = buttonFor(find(tr("Show or hide the AI panel")), bar);
    layout->addWidget(panelButton_);
#ifndef Q_OS_MACOS
    auto* more = new QToolButton(bar);
    more->setIcon(theme::icon(QStringLiteral("menu")));
    more->setIconSize({18, 18});
    more->setToolTip(tr("Menu"));
    more->setAccessibleName(tr("Menu"));
    more->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(more);
    actions_.fill(*menu);
    more->setMenu(menu);
    layout->addWidget(more);
#endif
    return bar;
}

// ---- tabs ------------------------------------------------------------------------------------------------

void MainWindow::connectTab(Tab& tab) {
    views_->addWidget(tab.view());
    connectPagePrompts(tab, *notices_, *this);
    connect(tab.page(), &QWebEnginePage::fullScreenRequested, this, &MainWindow::fullScreen);
    connect(
        tab.page(), &QWebEnginePage::windowCloseRequested, &tab,
        [this, &tab] { workspace_.tabs().close(workspace_.tabs().indexOf(&tab)); }, Qt::QueuedConnection);
}

void MainWindow::showCurrent(Tab* tab) {
    if (tab == nullptr) return;
    views_->setCurrentWidget(tab->view());
    address_->reset(tab->url());
    updateToolbar();
}

void MainWindow::updateToolbar() {
    const NavigationController::State state = workspace_.navigation().state();
    back_->setEnabled(state.canGoBack);
    forward_->setEnabled(state.canGoForward);
    stop_->setEnabled(state.loading);
    if (QAction* wanted = state.loading ? stop_ : reload_; reloadButton_->defaultAction() != wanted) {
        reloadButton_->removeAction(reloadButton_->defaultAction());
        reloadButton_->setDefaultAction(wanted);
    }
    progress_->setValue(state.loading ? std::max(state.progress, 8) : 0);
    address_->showUrl(state.url);
    const QString name = workspace_.context().isPrivate() ? tr("AURA (private)") : QStringLiteral("AURA");
    setWindowTitle(state.title.isEmpty() ? name : QStringLiteral("%1 - %2").arg(state.title.left(200), name));
}

void MainWindow::toggleBookmark() {
    const Tab* tab = workspace_.tabs().current();
    if (tab == nullptr || url::isInternal(tab->url())) return;
    BookmarkStore& bookmarks = workspace_.context().stores().bookmarks;
    bookmarks.contains(tab->url()) ? bookmarks.remove(tab->url()) : bookmarks.add(tab->url(), tab->title());
}

void MainWindow::zoom(double step) {
    if (const Tab* tab = workspace_.tabs().current()) {
        const double factor = step == 0 ? 1.0 : std::clamp(tab->page()->zoomFactor() + step, 0.25, 5.0);
        tab->page()->setZoomFactor(factor);
        notices_->inform(tr("Zoom %1 %").arg(qRound(factor * 100)));
    }
}

void MainWindow::fullScreen(QWebEngineFullScreenRequest request) {
    request.accept();
    const bool on = request.toggleOn();
    if (on) panelBeforeFullScreen_ = isPanelVisible();
    stripRow_->setVisible(!on);
    toolbar_->setVisible(!on);
    progress_->setVisible(!on);
    setPanelVisible(!on && panelBeforeFullScreen_);
    on ? showFullScreen() : showNormal();
    leaveFullScreen_->setEnabled(on);
    if (on)
        notices_->inform(tr("%1 is shown full screen. Press Escape to leave.").arg(request.origin().host()));
}

// ---- panels and dialogs ----------------------------------------------------------------------------------

void MainWindow::setPanelVisible(bool visible) {
    panel_->setVisible(visible);
}

bool MainWindow::isPanelVisible() const {
    return panel_->isVisibleTo(splitter_);
}

void MainWindow::openPalette() {
    auto* palette = new CommandPalette(actions_.all(), workspace_.tabs(), this);
    connect(palette, &CommandPalette::questionAsked, this, [this](const QString& text) {
        setPanelVisible(true);
        panel_->showChat();
        panel_->chat().ask(text);
    });
    palette->show();
}

void MainWindow::openActivity(int page) {
    if (!activity_) {
        activity_ = new ActivityDialog(workspace_.context(), ActivityDialog::Page(page), this);
        connect(activity_, &ActivityDialog::openRequested, this, [this](const QUrl& url) {
            workspace_.tabs().open(url);
            activateWindow();
        });
    }
    activity_->show(ActivityDialog::Page(page));
}

void MainWindow::openLibrary(const QString& documentId) {
    if (!library_) {
        library_ = new LibraryDialog(workspace_, this);
        connect(library_, &LibraryDialog::openRequested, this, [this](const QUrl& url) {
            workspace_.tabs().open(url);
            activateWindow();
        });
    }
    if (!documentId.isEmpty()) library_->showDocument(documentId);
    library_->show();
    library_->raise();
    library_->activateWindow();
}

void MainWindow::openSettings(int page) {
    auto* dialog = new SettingsDialog(workspace_.context(), workspace_.api(), catalog_, backend_,
                                      SettingsDialog::Page(page), this);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->show();
}

void MainWindow::openFile() {
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Open file"), {}, tr("Web pages and PDFs (*.pdf *.html *.htm *.txt *.svg);;All files (*)"));
    if (!path.isEmpty()) workspace_.tabs().open(QUrl::fromLocalFile(path));
}

void MainWindow::closeEvent(QCloseEvent* event) {
    const int running = workspace_.context().downloads().activeCount();
    if (running > 0 &&
        QMessageBox::question(
            this, tr("Downloads are running"),
            tr("Closing the window cancels %1. Close anyway?").arg(counted(running, "download"))) !=
            QMessageBox::Yes) {
        event->ignore();
        return;
    }
    workspace_.assistant().stop();
    workspace_.agent().cancel();
    workspace_.tabs().saveSession();
    QMainWindow::closeEvent(event);
}

}  // namespace aura
