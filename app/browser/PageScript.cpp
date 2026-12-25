#include "aura/browser/PageScript.h"

#include "aura/common/Log.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>

#include <memory>

namespace aura {

namespace {

const QString& source() {
    static const QString text = [] {
        QFile file(QStringLiteral(":/js/aura_page.js"));
        if (!file.open(QIODevice::ReadOnly)) qFatal("aura_page.js is missing from the resources");
        return QString::fromUtf8(file.readAll());
    }();
    return text;
}

}  // namespace

void PageScript::install(QWebEngineProfile& profile) {
    QWebEngineScript script;
    script.setName(QStringLiteral("aura-page"));
    script.setSourceCode(source());
    script.setInjectionPoint(QWebEngineScript::DocumentCreation);
    script.setWorldId(QWebEngineScript::ApplicationWorld);
    script.setRunsOnSubFrames(false);
    profile.scripts()->insert(script);
}

void PageScript::call(QWebEnginePage* page, const QString& function, const QJsonArray& arguments,
                      std::chrono::milliseconds timeout, QObject* context, Callback callback) {
    // Exactly one of answer, timeout and destruction of the page reaches the caller.
    struct Pending {
        Callback callback;
        QPointer<QObject> context;
        void finish(std::optional<QJsonValue> value) {
            if (!callback) return;
            const Callback run = std::move(callback);
            callback = nullptr;
            if (context) run(std::move(value));
        }
    };
    auto pending = std::make_shared<Pending>(Pending{std::move(callback), context});
    if (page == nullptr) {
        QTimer::singleShot(0, context, [pending] { pending->finish(std::nullopt); });
        return;
    }
    QTimer::singleShot(timeout, context, [pending] { pending->finish(std::nullopt); });

    const QString json = QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact));
    // The library is evaluated again if this document was created before it could be injected.
    const QString code = QStringLiteral("%1\nJSON.stringify({ value: window.__aura.%2(...%3) })")
                             .arg(source(), function, json);
    page->runJavaScript(
        code, QWebEngineScript::ApplicationWorld, [pending, function](const QVariant& result) {
            const QJsonObject object = QJsonDocument::fromJson(result.toString().toUtf8()).object();
            if (!object.contains(QStringLiteral("value"))) {
                qCDebug(lcBrowser) << "page script gave no result:" << function;
                pending->finish(std::nullopt);
                return;
            }
            pending->finish(object.value(QStringLiteral("value")));
        });
}

}  // namespace aura
