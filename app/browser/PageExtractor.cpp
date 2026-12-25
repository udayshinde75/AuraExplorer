#include "aura/browser/PageExtractor.h"

#include "aura/browser/PageScript.h"
#include "aura/common/Log.h"
#include "aura/common/UrlUtils.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QWebEnginePage>

#include <chrono>

namespace aura {

using namespace std::chrono_literals;

namespace {
constexpr qsizetype kMaxHtml = 5000000;
}

PageExtractor::PageExtractor(QWebEnginePage* page, QObject* parent) : QObject(parent), page_(page) {
    connect(page, &QWebEnginePage::loadStarted, this, &PageExtractor::invalidate);
}

void PageExtractor::isPdf(QObject* context, std::function<void(bool)> callback) {
    PageScript::call(page_, QStringLiteral("state"), {}, 1s, context,
                     [callback = std::move(callback)](const std::optional<QJsonValue>& state) {
                         callback(state && state->toObject().value(QStringLiteral("type")).toString() ==
                                               QLatin1String("application/pdf"));
                     });
}

void PageExtractor::extract(QObject* context, Callback callback) {
    if (!page_ || url::isInternal(page_->url())) {
        callback(std::nullopt);
        return;
    }
    PageScript::call(
        page_, QStringLiteral("state"), {}, 3s, this,
        [this, context = QPointer(context),
         callback = std::move(callback)](const std::optional<QJsonValue>& answer) {
            if (!context) return;
            if (!answer) {
                readHtml(context, callback);
                return;
            }
            const QJsonObject state = answer->toObject();
            if (state.value(QStringLiteral("type")).toString() == QLatin1String("application/pdf")) {
                callback(std::nullopt);
                return;
            }
            const QString fingerprint = state.value(QStringLiteral("fingerprint")).toString();
            if (cached_ && fingerprint == fingerprint_) {
                cached_->selection = state.value(QStringLiteral("selection")).toString();
                callback(cached_);
                return;
            }
            readContent(fingerprint, context, callback);
        });
}

void PageExtractor::readContent(const QString& fingerprint, QObject* context, Callback callback) {
    ++extractions_;
    QElapsedTimer timer;
    timer.start();
    PageScript::call(page_, QStringLiteral("content"), {}, 8s, this,
                     [this, fingerprint, timer, context = QPointer(context),
                      callback = std::move(callback)](const std::optional<QJsonValue>& answer) {
                         if (!context) return;
                         if (!answer || !page_) {
                             readHtml(context, callback);
                             return;
                         }
                         PageContent content = PageContent::fromJson(answer->toObject());
                         content.isPrivate = url::isPrivateContent(content.url);
                         qCInfo(lcBrowser)
                             << "read page:" << content.sections.size() << "sections," << content.textLength()
                             << "characters in" << timer.elapsed() << "ms";
                         cached_ = content;
                         fingerprint_ = fingerprint;
                         callback(cached_);
                     });
}

void PageExtractor::readHtml(QObject* context, Callback callback) {
    // Works with JavaScript turned off, and while a script keeps the page busy. The backend cleans it.
    if (!page_) {
        callback(std::nullopt);
        return;
    }
    ++extractions_;
    page_->toHtml([this, self = QPointer(this), context = QPointer(context),
                   callback = std::move(callback)](const QString& html) {
        if (!self || !context) return;
        if (!page_ || html.trimmed().isEmpty()) {
            callback(std::nullopt);
            return;
        }
        PageContent content;
        content.url = page_->url();
        content.title = page_->title();
        content.html = html.left(kMaxHtml);
        content.truncated = html.size() > kMaxHtml;
        content.isPrivate = url::isPrivateContent(content.url);
        callback(content);
    });
}

}  // namespace aura
