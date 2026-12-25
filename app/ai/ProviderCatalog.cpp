#include "aura/ai/ProviderCatalog.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace aura {

void ProviderCatalog::refresh() {
    if (loading_ || !api_.isConfigured()) return;
    loading_ = true;
    api_.get(QStringLiteral("providers"), this, [this](const Expected<QJsonDocument>& reply) {
        loading_ = false;
        if (const auto* json = std::get_if<QJsonDocument>(&reply)) {
            providers_ = ProviderStatus::listFromJson(json->object());
            sentenceTransformers_ =
                json->object().value(QStringLiteral("sentence_transformers_available")).toBool();
            known_ = true;
        } else {
            known_ = false;
        }
        emit changed();
    });
}

void ProviderCatalog::clear() {
    providers_.clear();
    known_ = false;
    emit changed();
}

ProviderStatus ProviderCatalog::provider(const QString& name) const {
    for (const ProviderStatus& status : providers_) {
        if (status.name == name) return status;
    }
    return {};
}

}  // namespace aura
