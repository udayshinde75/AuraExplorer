#include "aura/tabs/Tab.h"

#include "aura/browser/BrowserContext.h"
#include "aura/common/Log.h"
#include "aura/common/UrlUtils.h"

#include <QDataStream>
#include <QIODevice>
#include <QWebEngineHistory>

namespace aura {

Tab::Tab(BrowserContext& context, Kind kind, QObject* parent)
    : QObject(parent),
      page_(std::make_unique<WebPage>(kind == Kind::Agent ? context.agentProfile() : context.profile(),
                                      kind == Kind::Agent)),
      extractor_(std::make_unique<PageExtractor>(page_.get())),
      view_(std::make_unique<QWebEngineView>()) {
    static int nextId = 0;
    id_ = ++nextId;
    page_->setBackgroundColor(QColor(0x16, 0x18, 0x1d));  // no white flash before a page paints
    page_->setSiteGuard(context.stores().siteGuard);
    page_->setAllowedPrivateHosts(context.stores().settings.browser().agentPrivateHosts);
    view_->setPage(page_.get());

    connect(page_.get(), &QWebEnginePage::loadStarted, this, [this] {
        loading_ = true;
        crashed_ = false;
        progress_ = 0;
        emit changed();
    });
    connect(page_.get(), &QWebEnginePage::loadProgress, this, [this](int progress) {
        progress_ = progress;
        emit changed();
    });
    connect(page_.get(), &QWebEnginePage::loadFinished, this, [this](bool ok) {
        loading_ = false;
        progress_ = 100;
        requestedUrl_.clear();
        if (!ok) ++failedLoads_;
        if (ok && !url::isInternal(url())) {
            page_->setBackgroundColor(Qt::white);  // what pages without a background of their own expect
            emit visited(url(), title());
        }
        emit loadEnded(ok);
        emit changed();
    });
    connect(page_.get(), &QWebEnginePage::titleChanged, this, &Tab::changed);
    connect(page_.get(), &QWebEnginePage::urlChanged, this, &Tab::changed);
    connect(view_.get(), &QWebEngineView::iconChanged, this, &Tab::changed);
    connect(page_.get(), &QWebEnginePage::renderProcessTerminated, this,
            [this](QWebEnginePage::RenderProcessTerminationStatus status, int code) {
                if (status == QWebEnginePage::NormalTerminationStatus) return;
                qCWarning(lcBrowser) << "page process ended" << status << code;
                crashed_ = true;
                loading_ = false;
                ++failedLoads_;
                emit loadEnded(false);
                emit changed();
            });
}

Tab::~Tab() = default;

QUrl Tab::url() const {
    return isPending() ? pendingUrl_ : page_->url();
}

QUrl Tab::lastingUrl() const {
    const QUrl shown = url();
    if (shown.isEmpty()) return requestedUrl_;
    const QUrl blocked = url::blockedAddress(shown);
    return blocked.isEmpty() ? shown : blocked;
}

QString Tab::title() const {
    if (isPending()) return pendingTitle_.isEmpty() ? url::forDisplay(pendingUrl_) : pendingTitle_;
    if (page_->url() == url::startPage() || page_->url().isEmpty()) return tr("New Tab");
    return page_->title().isEmpty() ? url::forDisplay(page_->url()) : page_->title();
}

void Tab::setAdoptedByAgent(bool adopted) {
    adopted_ = adopted;
    emit changed();
}

void Tab::load(const QUrl& url) {
    pendingUrl_.clear();
    requestedUrl_ = url;
    page_->load(url);
}

void Tab::setPending(const QUrl& url, const QString& title) {
    pendingUrl_ = url;
    pendingTitle_ = title;
    emit changed();
}

void Tab::loadPending() {
    if (isPending()) load(QUrl(pendingUrl_));
}

void Tab::copyHistoryFrom(const Tab& other) {
    if (other.isPending()) {
        load(other.url());
        return;
    }
    QByteArray data;
    QDataStream out(&data, QIODevice::WriteOnly);
    out << *other.page()->history();
    QDataStream in(data);
    in >> *page_->history();
}

}  // namespace aura
