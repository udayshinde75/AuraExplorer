#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QObject>

#include <chrono>
#include <functional>
#include <optional>

QT_BEGIN_NAMESPACE
class QWebEnginePage;
class QWebEngineProfile;
QT_END_NAMESPACE

namespace aura {

/// Calls into resources/js/aura_page.js, which lives in an isolated world of every page.
class PageScript {
public:
    using Callback = std::function<void(std::optional<QJsonValue>)>;

    static void install(QWebEngineProfile& profile);

    /// Calls __aura.<function>(arguments...). Arguments are passed as JSON, never spliced in as code.
    /// The callback gets nullopt if the page cannot run scripts, does not answer in time or goes away.
    static void call(QWebEnginePage* page, const QString& function, const QJsonArray& arguments,
                     std::chrono::milliseconds timeout, QObject* context, Callback callback);
};

}  // namespace aura
