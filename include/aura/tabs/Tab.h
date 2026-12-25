#pragma once

#include "aura/browser/PageExtractor.h"
#include "aura/browser/WebPage.h"

#include <QIcon>
#include <QObject>
#include <QUrl>
#include <QWebEngineView>

#include <memory>

namespace aura {

class BrowserContext;

/// One tab: the view, its page and what is known about it. A restored tab loads only when it is first shown.
class Tab : public QObject {
    Q_OBJECT
public:
    enum class Kind { User, Agent };

    Tab(BrowserContext& context, Kind kind, QObject* parent = nullptr);
    ~Tab() override;

    int id() const { return id_; }
    bool isAgent() const { return page_->isAgent(); }
    /// A tab of the user that the agent was allowed to work in.
    bool isAdoptedByAgent() const { return adopted_; }
    void setAdoptedByAgent(bool adopted);

    QWebEngineView* view() const { return view_.get(); }
    WebPage* page() const { return page_.get(); }
    PageExtractor& extractor() const { return *extractor_; }

    QUrl url() const;
    QString title() const;
    /// The address that brings this tab back. Unlike url(), it is known before the first page arrives, and it
    /// is the site itself where a warning took its place: the site is checked again, as the lists may have
    /// changed.
    QUrl lastingUrl() const;
    QIcon icon() const { return view_->icon(); }
    bool isLoading() const { return loading_; }
    /// Counts loads that failed, so that a caller can tell whether one failed since it last looked.
    int failedLoads() const { return failedLoads_; }
    int progress() const { return progress_; }
    bool hasCrashed() const { return crashed_; }
    bool isPending() const { return !pendingUrl_.isEmpty(); }

    void load(const QUrl& url);
    /// Remembers an address without loading it.
    void setPending(const QUrl& url, const QString& title);
    void loadPending();
    void copyHistoryFrom(const Tab& other);

signals:
    void changed();
    void loadEnded(bool ok);
    void visited(const QUrl& url, const QString& title);

private:
    int id_;
    bool adopted_ = false;
    bool loading_ = false;
    int failedLoads_ = 0;
    bool crashed_ = false;
    int progress_ = 0;
    QUrl pendingUrl_;
    QUrl requestedUrl_;  // only while it loads
    QString pendingTitle_;
    // Destroyed in reverse order: the view has to go before the page it shows.
    std::unique_ptr<WebPage> page_;
    std::unique_ptr<PageExtractor> extractor_;
    std::unique_ptr<QWebEngineView> view_;
};

}  // namespace aura
