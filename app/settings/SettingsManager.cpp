#include "aura/settings/SettingsManager.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>

namespace aura {

namespace {

const auto kAiKey = QStringLiteral("ai");
const auto kBrowserKey = QStringLiteral("browser");

QJsonObject readObject(const KeyValueStore& store, const QString& key) {
    return QJsonDocument::fromJson(store.get(key).value_or(QString()).toUtf8()).object();
}

void writeObject(KeyValueStore& store, const QString& key, const QJsonObject& value) {
    store.set(key, QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact)));
}

}  // namespace

QString toString(AiMode mode) {
    switch (mode) {
        case AiMode::Cloud:
            return QStringLiteral("cloud");
        case AiMode::Hybrid:
            return QStringLiteral("hybrid");
        case AiMode::Local:
            break;
    }
    return QStringLiteral("local");
}

AiMode aiModeFromString(const QString& text) {
    if (text == QLatin1String("cloud")) return AiMode::Cloud;
    if (text == QLatin1String("hybrid")) return AiMode::Hybrid;
    return AiMode::Local;  // also for anything unknown: the choice that keeps content on this device
}

const QStringList& AiSettings::tasks() {
    static const QStringList names{QStringLiteral("chat"), QStringLiteral("summarize"),
                                   QStringLiteral("research"), QStringLiteral("documents"),
                                   QStringLiteral("agent")};
    return names;
}

QString AiSettings::defaultRoute(const QString& task) {
    const bool cloud = task == QLatin1String("research") || task == QLatin1String("agent");
    return cloud ? QStringLiteral("openai") : QStringLiteral("ollama");
}

QString AiSettings::providerFor(const QString& task) const {
    if (mode == AiMode::Local) return QStringLiteral("ollama");
    if (mode == AiMode::Cloud) return QStringLiteral("openai");
    if (task == QLatin1String("documents") && !allowPrivateToCloud) return QStringLiteral("ollama");
    return routing.value(task, defaultRoute(task));
}

QJsonObject AiSettings::toJson(const QString& provider) const {
    QJsonObject routes;
    for (auto it = routing.cbegin(); it != routing.cend(); ++it) routes.insert(it.key(), it.value());
    QJsonObject json{{QStringLiteral("mode"), toString(mode)},
                     {QStringLiteral("local_model"), localModel},
                     {QStringLiteral("cloud_model"), cloudModel},
                     {QStringLiteral("embedding_model"), embeddingModel},
                     {QStringLiteral("temperature"), temperature},
                     {QStringLiteral("max_output_tokens"), maxOutputTokens},
                     {QStringLiteral("context_window"), contextWindow},
                     {QStringLiteral("timeout_seconds"), timeoutSeconds},
                     {QStringLiteral("allow_private_to_cloud"), allowPrivateToCloud},
                     {QStringLiteral("routing"), routes}};
    if (!provider.isEmpty()) json.insert(QStringLiteral("provider"), provider);
    return json;
}

SettingsManager::SettingsManager(KeyValueStore& store, QObject* parent) : QObject(parent), store_(store) {
    const QJsonObject ai = readObject(store_, kAiKey);
    const AiSettings defaults;
    const auto number = [&ai](const char* key, double fallback, double low, double high) {
        return std::clamp(ai.value(QLatin1String(key)).toDouble(fallback), low, high);
    };
    ai_.mode = aiModeFromString(ai.value(QStringLiteral("mode")).toString());
    ai_.localModel = ai.value(QStringLiteral("local_model")).toString();
    ai_.cloudModel = ai.value(QStringLiteral("cloud_model")).toString();
    ai_.embeddingModel = ai.value(QStringLiteral("embedding_model")).toString();
    ai_.temperature = number("temperature", defaults.temperature, 0, 2);
    ai_.maxOutputTokens = int(number("max_output_tokens", defaults.maxOutputTokens, 16, 32768));
    ai_.contextWindow = int(number("context_window", defaults.contextWindow, 2048, 1000000));
    ai_.timeoutSeconds = int(number("timeout_seconds", defaults.timeoutSeconds, 1, 1800));
    ai_.allowPrivateToCloud = ai.value(QStringLiteral("allow_private_to_cloud")).toBool(false);
    const QJsonObject routes = ai.value(QStringLiteral("routing")).toObject();
    for (const QString& task : AiSettings::tasks()) {
        const QString route = routes.value(task).toString();
        if (route == QLatin1String("ollama") || route == QLatin1String("openai"))
            ai_.routing.insert(task, route);
    }

    const QJsonObject browser = readObject(store_, kBrowserKey);
    browser_.homePage = browser.value(QStringLiteral("home_page")).toString();
    const QString search = browser.value(QStringLiteral("search_template")).toString();
    if (search.contains(QLatin1String("%1"))) browser_.searchTemplate = search;
    browser_.restoreSession = browser.value(QStringLiteral("restore_session")).toBool(true);
    browser_.javascriptEnabled = browser.value(QStringLiteral("javascript")).toBool(true);
    browser_.warnDangerousSites = browser.value(QStringLiteral("warn_dangerous_sites")).toBool(true);
    browser_.downloadDirectory = browser.value(QStringLiteral("download_directory")).toString();
    browser_.agentMaxSteps = std::clamp(browser.value(QStringLiteral("agent_max_steps")).toInt(25), 1, 60);
    const QJsonArray hosts = browser.value(QStringLiteral("agent_private_hosts")).toArray();
    for (const QJsonValue& host : hosts) browser_.agentPrivateHosts << host.toString();
}

void SettingsManager::setAi(const AiSettings& settings) {
    ai_ = settings;
    writeObject(store_, kAiKey, ai_.toJson());
    emit aiChanged();
}

void SettingsManager::setBrowser(const BrowserSettings& settings) {
    browser_ = settings;
    writeObject(
        store_, kBrowserKey,
        {{QStringLiteral("home_page"), browser_.homePage},
         {QStringLiteral("search_template"), browser_.searchTemplate},
         {QStringLiteral("restore_session"), browser_.restoreSession},
         {QStringLiteral("javascript"), browser_.javascriptEnabled},
         {QStringLiteral("warn_dangerous_sites"), browser_.warnDangerousSites},
         {QStringLiteral("download_directory"), browser_.downloadDirectory},
         {QStringLiteral("agent_max_steps"), browser_.agentMaxSteps},
         {QStringLiteral("agent_private_hosts"), QJsonArray::fromStringList(browser_.agentPrivateHosts)}});
    emit browserChanged();
}

const QList<QPair<QString, QString>>& searchEngines() {
    static const QList<QPair<QString, QString>> engines{
        {QStringLiteral("DuckDuckGo"), QStringLiteral("https://duckduckgo.com/?q=%1")},
        {QStringLiteral("Google"), QStringLiteral("https://www.google.com/search?q=%1")},
        {QStringLiteral("Bing"), QStringLiteral("https://www.bing.com/search?q=%1")},
        {QStringLiteral("Brave"), QStringLiteral("https://search.brave.com/search?q=%1")},
        {QStringLiteral("Ecosia"), QStringLiteral("https://www.ecosia.org/search?q=%1")}};
    return engines;
}

}  // namespace aura
