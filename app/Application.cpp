#include "aura/Application.h"

#include "aura/browser/Workspace.h"
#include "aura/common/Log.h"
#include "aura/ui/MainWindow.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QInputDialog>
#include <QMessageBox>
#include <QProcess>
#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace aura {

/// One window with everything behind it. Members are destroyed in reverse: the window goes first, then the
/// tabs, and a private window's web profile last.
struct Application::Window {
    std::unique_ptr<BrowserContext> privateContext;
    std::unique_ptr<Workspace> workspace;
    std::unique_ptr<MainWindow> window;
};

Application::Application(QString profile, const QString& dataDir)
    : profile_(std::move(profile)),
      dataDir_(dataDir),
      lockFile_(QDir(dataDir).filePath(QStringLiteral("aura.lock"))),
      database_(QDir(dataDir).filePath(QStringLiteral("browser.db"))),
      history_(database_),
      bookmarks_(database_),
      session_(database_),
      downloads_(database_),
      values_(database_),
      settings_(values_),
      guard_(QDir(dataDir).filePath(QStringLiteral("safety"))),
      catalog_(api_) {
    lockFile_.setStaleLockTime(0);  // stale only if its process is gone
    connect(&backend_, &BackendProcess::stateChanged, this, [this](BackendProcess::State state) {
        if (state == BackendProcess::State::Ready) {
            api_.setEndpoint(backend_.url(), backend_.token());
            catalog_.refresh();
        } else {
            api_.clearEndpoint();
            catalog_.clear();
        }
    });
    connect(&settings_, &SettingsManager::browserChanged, this, [this] {
        // The list of private addresses for the agent is fixed when the backend starts.
        if (settings_.browser().agentPrivateHosts != backendHosts_) startBackend();
    });
}

Application::~Application() {
    for (const auto& entry : windows_) remember(*entry);  // for example when the system ends the session
    windows_.clear();
    backend_.stop();
}

bool Application::lock() {
    return lockFile_.tryLock(100);
}

QString Application::profileDirectory(const QString& root, const QString& profile) {
    return QDir(root).filePath(QStringLiteral("profiles/") + profile);
}

bool Application::isValidProfileName(const QString& name) {
    static const QRegularExpression allowed(QStringLiteral("^[\\p{L}\\p{N}_-][\\p{L}\\p{N} _-]{0,39}$"));
    return allowed.match(name).hasMatch() && !name.endsWith(QLatin1Char(' '));
}

void Application::start(const QList<QUrl>& addresses) {
    downloads_.markStaleAsInterrupted();
    context_ = std::make_unique<BrowserContext>(
        dataDir_, BrowserContext::Stores{history_, bookmarks_, downloads_, settings_, &guard_});
    // Another folder with the same two files, or "" to download nothing.
    if (qEnvironmentVariableIsSet("AURA_SITE_LISTS_URL"))
        guard_.setSource(QUrl(qEnvironmentVariable("AURA_SITE_LISTS_URL")));
    guard_.start();
    openWindow(false, addresses);
    startBackend();
}

void Application::startBackend() {
    backendHosts_ = settings_.browser().agentPrivateHosts;
    if (const QString external = qEnvironmentVariable("AURA_BACKEND_URL"); !external.isEmpty()) {
        backend_.attach(QUrl(external), qgetenv("AURA_SESSION_TOKEN"));
        return;
    }
    QString problem;
    if (auto config = BackendProcess::locate(dataDir_, &problem)) {
        config->agentPrivateHosts = backendHosts_;
        backend_.start(*config);
    } else {
        qCWarning(lcBackend).noquote() << problem;
        backend_.reportMissing(problem);
    }
}

MainWindow* Application::window() const {
    return windows_.empty() ? nullptr : windows_.front()->window.get();
}

Workspace* Application::workspace() const {
    return windows_.empty() ? nullptr : windows_.front()->workspace.get();
}

void Application::openWindow(bool isPrivate, const QList<QUrl>& addresses) {
    auto entry = std::make_unique<Window>();
    if (isPrivate) {
        entry->privateContext = std::make_unique<BrowserContext>(QString(), context_->stores());
    }
    entry->workspace = std::make_unique<Workspace>(isPrivate ? *entry->privateContext : *context_, api_);
    entry->window = std::make_unique<MainWindow>(*entry->workspace, catalog_, backend_);
    MainWindow* window = entry->window.get();
    TabManager& tabs = entry->workspace->tabs();
    windows_.push_back(std::move(entry));

    connect(window, &MainWindow::newWindowRequested, this, [this](bool secret) { openWindow(secret, {}); });
    connect(window, &MainWindow::profilesRequested, this, &Application::chooseProfile);
    connect(window, &MainWindow::retryBackendRequested, this, &Application::startBackend);

    if (!isPrivate && settings_.browser().restoreSession) tabs.restore(session_);
    for (const QUrl& address : addresses) tabs.open(address);
    if (tabs.count() == 0) tabs.open();
    if (!isPrivate) {
        tabs.persistTo(session_);
        const QByteArray geometry =
            QByteArray::fromBase64(values_.get(QStringLiteral("window")).value_or(QString()).toLatin1());
        if (!geometry.isEmpty()) window->restoreGeometry(geometry);
        window->setPanelVisible(values_.get(QStringLiteral("panel")).value_or(QStringLiteral("1")) ==
                                QLatin1String("1"));
    }
    window->installEventFilter(this);
    window->show();
}

bool Application::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Hide && !event->spontaneous()) {
        // A closed window is destroyed after the event has been handled.
        QMetaObject::invokeMethod(this, [this, watched] { closed(watched); }, Qt::QueuedConnection);
    }
    return QObject::eventFilter(watched, event);
}

void Application::remember(const Window& entry) {
    if (entry.privateContext) return;
    values_.set(QStringLiteral("window"), QString::fromLatin1(entry.window->saveGeometry().toBase64()));
    values_.set(QStringLiteral("panel"),
                entry.window->isPanelVisible() ? QStringLiteral("1") : QStringLiteral("0"));
}

void Application::closed(const QObject* window) {
    const auto entry = std::find_if(windows_.begin(), windows_.end(), [window](const auto& candidate) {
        return candidate->window.get() == window;
    });
    if (entry == windows_.end() || (*entry)->window->isVisible()) return;
    remember(**entry);
    windows_.erase(entry);
    if (windows_.empty()) QCoreApplication::quit();
}

void Application::chooseProfile() {
    const QDir profiles(QDir(dataDir_).filePath(QStringLiteral("..")));
    QStringList names = profiles.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    names.removeAll(profile_);
    bool ok = false;
    const QString name =
        QInputDialog::getItem(window(), tr("Switch profile"),
                              tr("This is the profile \"%1\". Choose another one, or type a new name.\n"
                                 "Every profile has its own logins, history and library.")
                                  .arg(profile_),
                              names, 0, true, &ok)
            .trimmed();
    if (!ok || name.isEmpty() || name == profile_) return;
    if (!isValidProfileName(name)) {
        QMessageBox::warning(window(), tr("Switch profile"),
                             tr("Use letters, digits, spaces, dashes and underscores only."));
        return;
    }
    // Its own process: profiles share no memory, cookies or backend.
    QProcess::startDetached(QCoreApplication::applicationFilePath(), {QStringLiteral("--profile"), name});
}

}  // namespace aura
