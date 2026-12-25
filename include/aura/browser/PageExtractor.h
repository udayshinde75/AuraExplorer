#pragma once

#include "aura/ai/PageContent.h"

#include <QObject>
#include <QPointer>

#include <functional>
#include <optional>

QT_BEGIN_NAMESPACE
class QWebEnginePage;
QT_END_NAMESPACE

namespace aura {

/// Reads the content of one page. The result is cached and read again only after the page has changed; the
/// text selection is always current.
class PageExtractor : public QObject {
    Q_OBJECT
public:
    using Callback = std::function<void(const std::optional<PageContent>&)>;

    explicit PageExtractor(QWebEnginePage* page, QObject* parent = nullptr);

    /// nullopt if there is nothing to read: internal pages, PDFs, pages that cannot be accessed.
    void extract(QObject* context, Callback callback);
    void isPdf(QObject* context, std::function<void(bool)> callback);
    void invalidate() { cached_.reset(); }

    /// How often the page was really read. For tests and diagnostics.
    int extractionCount() const { return extractions_; }

private:
    void readContent(const QString& fingerprint, QObject* context, Callback callback);
    void readHtml(QObject* context, Callback callback);

    QPointer<QWebEnginePage> page_;
    std::optional<PageContent> cached_;
    QString fingerprint_;
    int extractions_ = 0;
};

}  // namespace aura
