#pragma once

#include "aura/storage/Stores.h"

#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>

namespace aura {

enum class AiMode { Local, Cloud, Hybrid };

QString toString(AiMode mode);
AiMode aiModeFromString(const QString& text);

/// Everything the backend needs to know to run a request. The browser owns these settings and sends them
/// with every call, so there is no second copy that could disagree.
struct AiSettings {
    AiMode mode = AiMode::Local;
    QString localModel;
    QString cloudModel;
    QString embeddingModel;  // "", "ollama:<model>" or "sentence-transformers:<model>"
    double temperature = 0.2;
    int maxOutputTokens = 1024;
    int contextWindow = 8192;
    int timeoutSeconds = 180;
    bool allowPrivateToCloud = false;
    QMap<QString, QString> routing;  // task -> "ollama" | "openai", for hybrid mode

    /// `provider` is a one-off choice by the user, such as an approved fallback.
    QJsonObject toJson(const QString& provider = {}) const;
    /// The provider a task goes to, as far as it can be told without the backend.
    QString providerFor(const QString& task) const;

    static const QStringList& tasks();
    static QString defaultRoute(const QString& task);
};

struct BrowserSettings {
    QString homePage;  // empty: the start page
    QString searchTemplate = QStringLiteral("https://duckduckgo.com/?q=%1");
    bool restoreSession = true;
    bool javascriptEnabled = true;
    bool warnDangerousSites = true;
    QString downloadDirectory;  // empty: the system's download folder
    QStringList agentPrivateHosts;
    int agentMaxSteps = 25;
};

class SettingsManager : public QObject {
    Q_OBJECT
public:
    explicit SettingsManager(KeyValueStore& store, QObject* parent = nullptr);

    const AiSettings& ai() const { return ai_; }
    const BrowserSettings& browser() const { return browser_; }
    void setAi(const AiSettings& settings);
    void setBrowser(const BrowserSettings& settings);

signals:
    void aiChanged();
    void browserChanged();

private:
    KeyValueStore& store_;
    AiSettings ai_;
    BrowserSettings browser_;
};

/// Search engines offered in the settings: name and template.
const QList<QPair<QString, QString>>& searchEngines();

}  // namespace aura
