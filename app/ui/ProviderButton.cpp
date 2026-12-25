#include "aura/ui/ProviderButton.h"

#include "aura/ui/MessageView.h"

#include <QActionGroup>
#include <QMenu>

namespace aura {

QString effectiveModel(const AiSettings& settings, const ProviderCatalog& catalog, const QString& provider) {
    const bool cloud = provider == QLatin1String("openai");
    if (const QString& chosen = cloud ? settings.cloudModel : settings.localModel; !chosen.isEmpty()) {
        return chosen;
    }
    if (cloud) return {};  // the backend has the default
    return catalog.provider(provider).models.value(0);
}

ProviderButton::ProviderButton(SettingsManager& settings, ProviderCatalog& catalog, QWidget* parent)
    : QToolButton(parent), settings_(settings), catalog_(catalog) {
    setPopupMode(QToolButton::InstantPopup);
    setToolButtonStyle(Qt::ToolButtonTextOnly);
    setAccessibleName(tr("AI provider and model"));
    auto* menu = new QMenu(this);
    setMenu(menu);
    connect(menu, &QMenu::aboutToShow, this, [this] {
        catalog_
            .refresh();  // the list is rebuilt when next opened; what is shown now is the last known state
        fillMenu();
    });
    connect(&settings_, &SettingsManager::aiChanged, this, &ProviderButton::refresh);
    connect(&catalog_, &ProviderCatalog::changed, this, &ProviderButton::refresh);
    refresh();
}

void ProviderButton::setTask(const QString& task) {
    task_ = task;
    refresh();
}

void ProviderButton::refresh() {
    const QString provider = settings_.ai().providerFor(task_);
    const QString model = effectiveModel(settings_.ai(), catalog_, provider);
    const ProviderStatus status = catalog_.provider(provider);
    QString text = providerLabel(provider, model);
    if (catalog_.isKnown() && !status.healthy) text += tr(" · not available");
    setText(text);
    setToolTip(status.detail.isEmpty() ? tr("Provider and model for this kind of request") : status.detail);
}

void ProviderButton::fillMenu() {
    menu()->clear();
    const auto group = [this](const QString& title) {
        menu()->addSection(title);
        auto* actions = new QActionGroup(menu());
        connect(menu(), &QMenu::aboutToHide, actions, &QObject::deleteLater);
        return actions;
    };
    const auto add = [this](QActionGroup* actions, const QString& label, bool checked, auto change) {
        QAction* action = menu()->addAction(label);
        action->setCheckable(true);
        action->setChecked(checked);
        actions->addAction(action);
        connect(action, &QAction::triggered, this, [this, change] {
            AiSettings ai = settings_.ai();
            change(ai);
            settings_.setAi(ai);
        });
    };
    const AiSettings& ai = settings_.ai();
    QActionGroup* modes = group(tr("Where answers come from"));
    add(modes, tr("This device only"), ai.mode == AiMode::Local,
        [](AiSettings& s) { s.mode = AiMode::Local; });
    add(modes, tr("Hybrid: by kind of task"), ai.mode == AiMode::Hybrid,
        [](AiSettings& s) { s.mode = AiMode::Hybrid; });
    add(modes, tr("OpenAI (cloud)"), ai.mode == AiMode::Cloud, [](AiSettings& s) { s.mode = AiMode::Cloud; });

    const auto models = [&](const QString& provider, const QString& title, const QString& chosen,
                            auto member) {
        const QStringList names = catalog_.provider(provider).models;
        if (names.isEmpty()) return;
        QActionGroup* actions = group(title);
        for (const QString& name : names.mid(0, 15)) {
            add(actions, name, name == (chosen.isEmpty() ? effectiveModel(ai, catalog_, provider) : chosen),
                [name, member](AiSettings& s) { s.*member = name; });
        }
    };
    models(QStringLiteral("ollama"), tr("Local model"), ai.localModel, &AiSettings::localModel);
    if (ai.mode != AiMode::Local)
        models(QStringLiteral("openai"), tr("Cloud model"), ai.cloudModel, &AiSettings::cloudModel);
    menu()->addSeparator();
    menu()->addAction(tr("AI settings…"), this, &ProviderButton::settingsRequested);
}

}  // namespace aura
