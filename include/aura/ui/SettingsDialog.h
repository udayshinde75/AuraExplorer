#pragma once

#include "aura/ai/BackendProcess.h"
#include "aura/ai/ProviderCatalog.h"
#include "aura/browser/BrowserContext.h"

#include <QDialog>

QT_BEGIN_NAMESPACE
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QTabWidget;
QT_END_NAMESPACE

namespace aura {

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    enum class Page { Browser, Ai, Agent, Data };

    SettingsDialog(BrowserContext& context, ApiClient& api, ProviderCatalog& catalog, BackendProcess& backend,
                   Page page, QWidget* parent = nullptr);

private:
    QWidget* browserPage();
    QWidget* aiPage();
    QWidget* agentPage();
    QWidget* dataPage();
    void showProviders();
    QString siteListStatus() const;
    void save();
    void clearData();

    BrowserContext& context_;
    ApiClient& api_;
    ProviderCatalog& catalog_;
    BackendProcess& backend_;
    AiSettings ai_;
    BrowserSettings browser_;

    QLineEdit* home_ = nullptr;
    QComboBox* search_ = nullptr;
    QCheckBox* restore_ = nullptr;
    QCheckBox* scripts_ = nullptr;
    QCheckBox* dangerous_ = nullptr;
    QLineEdit* downloads_ = nullptr;

    QComboBox* mode_ = nullptr;
    QLabel* localStatus_ = nullptr;
    QComboBox* localModel_ = nullptr;
    QLabel* cloudStatus_ = nullptr;
    QComboBox* cloudModel_ = nullptr;
    QComboBox* embedding_ = nullptr;
    QCheckBox* privateToCloud_ = nullptr;
    QMap<QString, QComboBox*> routes_;
    QDoubleSpinBox* temperature_ = nullptr;
    QSpinBox* maxTokens_ = nullptr;
    QSpinBox* contextWindow_ = nullptr;
    QSpinBox* timeout_ = nullptr;

    QSpinBox* steps_ = nullptr;
    QLineEdit* privateHosts_ = nullptr;

    QMap<QString, QCheckBox*> data_;
    QLabel* dataNote_ = nullptr;
};

}  // namespace aura
