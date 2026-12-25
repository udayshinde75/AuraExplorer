#include "aura/ai/BackendProcess.h"

#include "aura/common/Log.h"
#include "aura/common/UrlUtils.h"
#include "aura/settings/CredentialStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QtConcurrent>

#include <array>
#include <chrono>

namespace aura {

using namespace std::chrono_literals;

namespace {

constexpr auto kStartTimeout = 60s;  // the first start compiles Python bytecode on a cold disk
constexpr int kMaxRestarts = 3;

QString pythonIn(const QString& venv) {
    return QDir(venv).filePath(QStringLiteral("bin/python3"));
}

}  // namespace

QByteArray makeSessionToken() {
    std::array<quint32, 8> words{};
    QRandomGenerator::system()->fillRange(words.data(), words.size());
    return QByteArray(reinterpret_cast<const char*>(words.data()), sizeof(words))
        .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

std::optional<BackendProcess::Config> BackendProcess::locate(const QString& dataDir, QString* problem) {
    QStringList folders;
    const QDir here(QCoreApplication::applicationDirPath());
    folders << here.absoluteFilePath(QStringLiteral("../Resources/backend"))    // macOS bundle
            << here.absoluteFilePath(QStringLiteral("../share/aura/backend"));  // Linux install
#ifdef AURA_SOURCE_DIR
    folders << QStringLiteral(AURA_SOURCE_DIR "/backend");
#endif
    // What the user chose is used or reported, never silently replaced.
    if (const QString chosen = qEnvironmentVariable("AURA_BACKEND_DIR"); !chosen.isEmpty())
        folders = QStringList{chosen};
    QString backend;
    for (const QString& folder : std::as_const(folders)) {
        if (QFileInfo::exists(QDir(folder).filePath(QStringLiteral("app/__main__.py")))) {
            backend = QDir::cleanPath(folder);
            break;
        }
    }
    if (backend.isEmpty()) {
        *problem = QStringLiteral("The AI backend is not installed.");
        return std::nullopt;
    }
    // A virtual environment cannot live inside a signed app bundle, so an installed app uses one in the
    // user's data folder. scripts/setup.sh creates either.
    QStringList interpreters;
    interpreters << pythonIn(QDir(dataDir).filePath(QStringLiteral("venv")))
                 << pythonIn(QDir(backend).filePath(QStringLiteral(".venv")));
    if (const QString chosen = qEnvironmentVariable("AURA_PYTHON"); !chosen.isEmpty())
        interpreters = QStringList{chosen};
    for (const QString& python : std::as_const(interpreters)) {
        if (QFileInfo(python).isExecutable()) return Config{python, backend, dataDir, {}};
    }
    *problem = QStringLiteral("The AI backend's Python environment is missing. Run scripts/setup.sh once.");
    return std::nullopt;
}

BackendProcess::BackendProcess(QObject* parent) : QObject(parent) {
    connect(&process_, &QProcess::readyReadStandardOutput, this, &BackendProcess::readOutput);
    connect(&process_, &QProcess::readyReadStandardError, this, &BackendProcess::readLog);
    connect(&process_, &QProcess::finished, this, &BackendProcess::handleExit);
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        startTimer_.stop();
        setState(State::Failed,
                 QStringLiteral("The AI backend could not be started: %1").arg(process_.errorString()));
    });
    startTimer_.setSingleShot(true);
    connect(&startTimer_, &QTimer::timeout, this, [this] {
        stopping_ = true;  // do not treat the kill as a crash
        process_.kill();
        setState(State::Failed, QStringLiteral("The AI backend did not start in time."));
    });
}

BackendProcess::~BackendProcess() {
    blockSignals(true);
    stop();
}

void BackendProcess::start(const Config& config) {
    config_ = config;
    restart();
}

void BackendProcess::launch() {
    stopping_ = false;
    setState(State::Starting);
    if (!qEnvironmentVariable("OPENAI_API_KEY").isEmpty()) {
        keySource_ = QStringLiteral("environment");
        startProcess({});
        return;
    }
    // The credential store may ask the user for permission, so it is not queried on the GUI thread.
    QtConcurrent::run([] {
        return credentials::load(credentials::kOpenAiAccount);
    }).then(this, [this](const std::optional<std::string>& key) {
        if (state_ != State::Starting || process_.state() != QProcess::NotRunning) return;
        keySource_ = key ? QStringLiteral("keychain") : QString();
        startProcess(key ? QString::fromStdString(*key) : QString());
    });
}

void BackendProcess::startProcess(const QString& storedKey) {
    token_ = makeSessionToken();
    outputBuffer_.clear();
    lastLogLine_.clear();

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("AURA_SESSION_TOKEN"), QString::fromLatin1(token_));
    env.insert(QStringLiteral("AURA_DATA_DIR"), config_->dataDir);
    env.insert(QStringLiteral("AURA_BIND_HOST"), QStringLiteral("127.0.0.1"));
    env.insert(QStringLiteral("AURA_PORT"), QStringLiteral("0"));
    env.insert(QStringLiteral("AURA_AGENT_ALLOW_PRIVATE_HOSTS"),
               config_->agentPrivateHosts.join(QLatin1Char(',')));
    env.insert(QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1"));
    env.insert(QStringLiteral("PYTHONDONTWRITEBYTECODE"),
               QStringLiteral("1"));  // a signed bundle must not change
    env.remove(QStringLiteral("PYTHONPATH"));
    env.remove(QStringLiteral("PYTHONHOME"));
    if (!storedKey.isEmpty()) env.insert(QStringLiteral("OPENAI_API_KEY"), storedKey);
    process_.setProcessEnvironment(env);
    process_.setWorkingDirectory(config_->backendDir);
    process_.setProgram(config_->python);
    process_.setArguments({QStringLiteral("-m"), QStringLiteral("app"), QStringLiteral("--parent-pipe")});
    process_.start();
    startTimer_.start(kStartTimeout);
}

void BackendProcess::attach(const QUrl& url, const QByteArray& token) {
    stop();
    config_.reset();
    if (!url::isWeb(url) ||
        !(url.host() == QLatin1String("localhost") || QHostAddress(url.host()).isLoopback())) {
        setState(State::Failed, QStringLiteral("AURA_BACKEND_URL must be an address on this computer."));
        return;
    }
    url_ = url;
    token_ = token;
    setState(State::Ready);
}

void BackendProcess::stop() {
    startTimer_.stop();
    restartPending_ = false;
    if (process_.state() != QProcess::NotRunning) {
        stopping_ = true;
        // Closing its standard input asks the backend to finish. Force only if it does not.
        process_.closeWriteChannel();
        if (!process_.waitForFinished(2500)) {
            process_.kill();
            process_.waitForFinished(1000);
        }
    }
    url_.clear();
    token_.clear();
    setState(State::Stopped);
}

void BackendProcess::restart() {
    if (!config_) return;
    restarts_ = 0;
    if (process_.state() == QProcess::NotRunning) {
        launch();
        return;
    }
    // Without blocking: handleExit() continues once the old process is gone.
    restartPending_ = true;
    startTimer_.stop();
    setState(State::Starting);
    process_.closeWriteChannel();
    QTimer::singleShot(2500, &process_, [this] {
        if (restartPending_) process_.kill();
    });
}

void BackendProcess::readOutput() {
    outputBuffer_ += process_.readAllStandardOutput();
    if (state_ != State::Starting) {
        outputBuffer_.clear();
        return;
    }
    const qsizetype end = outputBuffer_.indexOf('\n');
    if (end < 0) return;
    const QByteArray line = outputBuffer_.left(end);
    static const QByteArray prefix("AURA_READY ");
    const int port =
        QJsonDocument::fromJson(line.mid(prefix.size())).object().value(QStringLiteral("port")).toInt();
    if (!line.startsWith(prefix) || port <= 0) return;
    startTimer_.stop();
    url_ = QUrl(QStringLiteral("http://127.0.0.1:%1").arg(port));
    qCInfo(lcBackend) << "ready on port" << port;
    setState(State::Ready);
}

void BackendProcess::readLog() {
    const QList<QByteArray> lines = process_.readAllStandardError().split('\n');
    for (const QByteArray& line : lines) {
        if (line.trimmed().isEmpty()) continue;
        lastLogLine_ = QString::fromUtf8(line).left(300);
        qCDebug(lcBackend).noquote() << lastLogLine_;
    }
}

void BackendProcess::handleExit(int exitCode, QProcess::ExitStatus status) {
    startTimer_.stop();
    if (restartPending_) {
        restartPending_ = false;
        launch();
        return;
    }
    if (stopping_ || state_ == State::Failed) return;
    qCWarning(lcBackend) << "exited unexpectedly" << exitCode << status << lastLogLine_;
    // One that never became ready would fail again in the same way.
    if (state_ == State::Ready && restarts_ < kMaxRestarts) {
        ++restarts_;
        setState(State::Starting);
        QTimer::singleShot(500ms * restarts_, this, [this] {
            if (state_ == State::Starting && process_.state() == QProcess::NotRunning) launch();
        });
        return;
    }
    setState(State::Failed, QStringLiteral("The AI backend stopped unexpectedly. %1").arg(lastLogLine_));
}

void BackendProcess::setState(State state, const QString& problem) {
    problem_ = problem;
    if (state_ == state) return;
    state_ = state;
    emit stateChanged(state);
}

}  // namespace aura
