#pragma once

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>
#include <QUrl>

#include <optional>

namespace aura {

/// Starts and supervises the Python backend. The browser never waits for it: state changes arrive as signals.
class BackendProcess : public QObject {
    Q_OBJECT
public:
    enum class State { Stopped, Starting, Ready, Failed };
    Q_ENUM(State)

    struct Config {
        QString python;      // interpreter of the virtual environment
        QString backendDir;  // directory that contains the 'app' package
        QString dataDir;
        QStringList agentPrivateHosts;
    };

    /// Finds an installed backend: next to the app bundle, in the data folder, or in the source tree.
    /// nullopt, with a user-readable reason, if there is none.
    static std::optional<Config> locate(const QString& dataDir, QString* problem);

    explicit BackendProcess(QObject* parent = nullptr);
    ~BackendProcess() override;

    /// Replaces a backend that is already running.
    void start(const Config& config);
    /// Uses a backend somebody else started (AURA_BACKEND_URL). Loopback addresses only.
    void attach(const QUrl& url, const QByteArray& token);
    /// Records why there is no backend to start.
    void reportMissing(const QString& problem) { setState(State::Failed, problem); }
    void stop();
    void restart();

    State state() const { return state_; }
    QString problem() const { return problem_; }
    QUrl url() const { return url_; }
    QByteArray token() const { return token_; }
    /// Where the key for the cloud provider came from: "environment", "keychain" or "".
    QString keySource() const { return keySource_; }

signals:
    void stateChanged(aura::BackendProcess::State state);

private:
    void launch();
    void startProcess(const QString& storedKey);
    void readOutput();
    void readLog();
    void handleExit(int exitCode, QProcess::ExitStatus status);
    void setState(State state, const QString& problem = {});

    QProcess process_;
    QTimer startTimer_;
    std::optional<Config> config_;
    QByteArray outputBuffer_;
    QByteArray token_;
    QUrl url_;
    QString problem_;
    QString keySource_;
    QString lastLogLine_;
    State state_ = State::Stopped;
    int restarts_ = 0;
    bool stopping_ = false;
    bool restartPending_ = false;
};

QByteArray makeSessionToken();

}  // namespace aura
