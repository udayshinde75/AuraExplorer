#include "aura/Application.h"
#include "aura/common/Log.h"
#include "aura/common/Resources.h"
#include "aura/common/UrlUtils.h"
#include "aura/settings/CredentialStore.h"
#include "aura/ui/Theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QMessageBox>
#include <QSocketNotifier>
#include <QStandardPaths>

#include <csignal>
#include <cstdio>
#include <iostream>
#include <string>
#include <termios.h>
#include <unistd.h>

namespace {

/// Reads a line without showing it. The key never appears in the arguments, the history of the shell or a
/// log.
std::string readSecret() {
    termios saved{};
    const bool terminal = isatty(STDIN_FILENO) != 0 && tcgetattr(STDIN_FILENO, &saved) == 0;
    if (terminal) {
        std::cout << "OpenAI API key (input is hidden): " << std::flush;
        termios hidden = saved;
        hidden.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden);
    }
    std::string secret;
    std::getline(std::cin, secret);
    if (terminal) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved);
        std::cout << '\n';
    }
    const auto first = secret.find_first_not_of(" \t\r\n");
    const auto last = secret.find_last_not_of(" \t\r\n");
    return first == std::string::npos ? std::string() : secret.substr(first, last - first + 1);
}

int storeKey() {
    if (!aura::credentials::available()) {
        std::cerr << "No credential store is available. Set OPENAI_API_KEY in the environment instead.\n";
        return 1;
    }
    const std::string key = readSecret();
    if (key.empty()) {
        std::cerr << "No key was entered. Nothing has changed.\n";
        return 1;
    }
    if (!aura::credentials::save(aura::credentials::kOpenAiAccount, key)) {
        std::cerr << "The credential store refused to save the key.\n";
        return 1;
    }
    std::cout << "Saved. AURA uses it from its next start.\n";
    return 0;
}

int removeKey() {
    const bool removed = aura::credentials::remove(aura::credentials::kOpenAiAccount);
    std::cout << (removed ? "Removed.\n" : "There was no stored key.\n");
    return removed ? 0 : 1;
}

int signalPipe[2] = {-1, -1};

/// Ends the program in an orderly way on `kill` and Ctrl+C. A signal handler may do almost nothing, so it
/// only writes a byte that wakes the event loop.
void quitOnSignals(QCoreApplication& app) {
    if (pipe(signalPipe) != 0) return;
    auto* notifier = new QSocketNotifier(signalPipe[0], QSocketNotifier::Read, &app);
    QObject::connect(notifier, &QSocketNotifier::activated, &app, [notifier] {
        notifier->setEnabled(false);
        QCoreApplication::quit();
    });
    struct sigaction action {};
    action.sa_handler = [](int) {
        const char byte = 1;
        [[maybe_unused]] const auto written = write(signalPipe[1], &byte, 1);
    };
    action.sa_flags = SA_RESTART | static_cast<int>(SA_RESETHAND);  // a second signal ends it at once
    for (const int number : {SIGTERM, SIGINT, SIGHUP}) sigaction(number, &action, nullptr);
}

}  // namespace

int main(int argc, char* argv[]) {
    // These need no window, and must work in a terminal without a display.
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--store-openai-key") return storeKey();
        if (argument == "--remove-openai-key") return removeKey();
    }

    aura::loadResources();
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("AURA"));
    QApplication::setApplicationVersion(QStringLiteral(AURA_VERSION));
    QApplication::setDesktopFileName(QStringLiteral("aura"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/aura.svg")));
    QApplication::setQuitOnLastWindowClosed(false);  // Application ends the program after cleaning up

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("AI-native desktop browser"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption profileOption(
        QStringLiteral("profile"),
        QStringLiteral("Use the profile <name>, with its own logins, history and library."),
        QStringLiteral("name"), QStringLiteral("default"));
    const QCommandLineOption dataOption(QStringLiteral("data-dir"),
                                        QStringLiteral("Keep all profiles below <directory>."),
                                        QStringLiteral("directory"));
    parser.addOptions(
        {profileOption,
         dataOption,
         {QStringLiteral("store-openai-key"),
          QStringLiteral("Read an OpenAI key and put it into the system's credential store.")},
         {QStringLiteral("remove-openai-key"), QStringLiteral("Remove the stored OpenAI key.")}});
    parser.addPositionalArgument(QStringLiteral("addresses"), QStringLiteral("Addresses or files to open."),
                                 QStringLiteral("[addresses...]"));
    parser.process(app);

    const QString profile = parser.value(profileOption);
    if (!aura::Application::isValidProfileName(profile)) {
        std::fputs("A profile name has letters, digits, spaces, dashes and underscores only.\n", stderr);
        return 2;
    }
    const QString root = parser.isSet(dataOption)
                             ? QDir(parser.value(dataOption)).absolutePath()
                             : QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString dataDir = aura::Application::profileDirectory(root, profile);
    if (!QDir().mkpath(dataDir)) {
        std::fprintf(stderr, "Cannot create %s\n", qPrintable(dataDir));
        return 1;
    }
    // Only the user may look into it.
    QFile::setPermissions(dataDir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);

    aura::theme::apply(app);
    try {
        aura::Application application(profile, dataDir);
        if (!application.lock()) {
            QMessageBox::information(
                nullptr, QStringLiteral("AURA"),
                QObject::tr("AURA is already running with the profile \"%1\".").arg(profile));
            return 0;
        }
        QList<QUrl> addresses;
        for (const QString& argument : parser.positionalArguments()) {
            const QUrl url = QUrl::fromUserInput(argument, QDir::currentPath(), QUrl::AssumeLocalFile);
            if (aura::url::isWeb(url) || url.isLocalFile()) addresses << url;
        }
        quitOnSignals(app);
        application.start(addresses);
        return QApplication::exec();
    } catch (const aura::DatabaseError& error) {
        qCCritical(aura::lcStorage) << error.what();
        QMessageBox::critical(
            nullptr, QStringLiteral("AURA"),
            QObject::tr("AURA cannot open its database: %1").arg(QString::fromUtf8(error.what())));
        return 1;
    }
}
