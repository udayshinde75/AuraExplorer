#pragma once

#include "aura/ai/ProviderCatalog.h"
#include "aura/settings/SettingsManager.h"

#include <QToolButton>

namespace aura {

/// Shows which provider and model answer, and lets the user change that. A cloud provider is always named as
/// such.
class ProviderButton : public QToolButton {
    Q_OBJECT
public:
    ProviderButton(SettingsManager& settings, ProviderCatalog& catalog, QWidget* parent = nullptr);

    /// The kind of work the label describes: "chat", "documents", "agent", ...
    void setTask(const QString& task);

signals:
    void settingsRequested();

private:
    void refresh();
    void fillMenu();

    SettingsManager& settings_;
    ProviderCatalog& catalog_;
    QString task_ = QStringLiteral("chat");
};

/// The model that will be used when none has been chosen, or an empty string.
QString effectiveModel(const AiSettings& settings, const ProviderCatalog& catalog, const QString& provider);

}  // namespace aura
