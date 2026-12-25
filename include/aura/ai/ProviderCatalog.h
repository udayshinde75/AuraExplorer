#pragma once

#include "aura/ai/ApiClient.h"

#include <QObject>

namespace aura {

/// Which providers and models exist right now, as last reported by the backend.
class ProviderCatalog : public QObject {
    Q_OBJECT
public:
    explicit ProviderCatalog(ApiClient& api, QObject* parent = nullptr) : QObject(parent), api_(api) {}

    void refresh();
    void clear();
    bool isKnown() const { return known_; }
    /// A default-constructed status if nothing is known about it.
    ProviderStatus provider(const QString& name) const;
    bool hasSentenceTransformers() const { return sentenceTransformers_; }

signals:
    void changed();

private:
    ApiClient& api_;
    QList<ProviderStatus> providers_;
    bool sentenceTransformers_ = false;
    bool known_ = false;
    bool loading_ = false;
};

}  // namespace aura
