#include "aura/ui/SettingsDialog.h"

#include "aura/common/Text.h"
#include "aura/safety/SiteGuard.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>

#include <algorithm>

namespace aura {

namespace {

QLabel* note(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setProperty("role", "small");
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

QFormLayout* form(QWidget* page) {
    auto* layout = new QFormLayout(page);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setVerticalSpacing(10);
    layout->setHorizontalSpacing(16);
    layout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    layout->setLabelAlignment(Qt::AlignLeft);
    return layout;
}

QSpinBox* spin(int low, int high, int step, int value, const QString& suffix, QWidget* parent) {
    auto* box = new QSpinBox(parent);
    box->setRange(low, high);
    box->setSingleStep(step);
    box->setValue(value);
    box->setSuffix(suffix);
    return box;
}

/// An editable list whose first entry means "whatever is available".
QComboBox* modelBox(const QString& value, const QString& placeholder, QWidget* parent) {
    auto* box = new QComboBox(parent);
    box->setMinimumWidth(240);
    box->setEditable(true);
    box->setInsertPolicy(QComboBox::NoInsert);
    box->lineEdit()->setPlaceholderText(placeholder);
    box->setCurrentText(value);
    return box;
}

void offer(QComboBox* box, const QStringList& models) {
    const QString text = box->currentText();
    const QSignalBlocker blocker(box);
    box->clear();
    box->addItem(QString());
    box->addItems(models);
    box->setCurrentText(text);
}

QString taskLabel(const QString& task) {
    if (task == QLatin1String("chat")) return SettingsDialog::tr("Questions");
    if (task == QLatin1String("summarize")) return SettingsDialog::tr("Summaries");
    if (task == QLatin1String("research")) return SettingsDialog::tr("Research and comparison");
    if (task == QLatin1String("documents")) return SettingsDialog::tr("Library");
    return SettingsDialog::tr("Agent");
}

}  // namespace

SettingsDialog::SettingsDialog(BrowserContext& context, ApiClient& api, ProviderCatalog& catalog,
                               BackendProcess& backend, Page page, QWidget* parent)
    : QDialog(parent),
      context_(context),
      api_(api),
      catalog_(catalog),
      backend_(backend),
      ai_(context.stores().settings.ai()),
      browser_(context.stores().settings.browser()) {
    setWindowTitle(tr("Settings"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(640, 620);
    auto* layout = new QVBoxLayout(this);
    auto* pages = new QTabWidget(this);
    pages->addTab(browserPage(), tr("Browser"));
    pages->addTab(aiPage(), tr("AI"));
    pages->addTab(agentPage(), tr("Agent"));
    pages->addTab(dataPage(), tr("Data"));
    pages->setCurrentIndex(int(page));
    layout->addWidget(pages, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Save)->setProperty("primary", true);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::save);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(&catalog_, &ProviderCatalog::changed, this, &SettingsDialog::showProviders);
    connect(&backend_, &BackendProcess::stateChanged, this, &SettingsDialog::showProviders);
    showProviders();
    catalog_.refresh();
}

QWidget* SettingsDialog::browserPage() {
    auto* page = new QWidget(this);
    auto* layout = form(page);
    home_ = new QLineEdit(browser_.homePage, page);
    home_->setPlaceholderText(tr("AURA's start page"));
    layout->addRow(tr("Home page"), home_);
    search_ = new QComboBox(page);
    for (const auto& [name, address] : searchEngines()) search_->addItem(name, address);
    if (search_->findData(browser_.searchTemplate) < 0)
        search_->addItem(tr("Custom"), browser_.searchTemplate);
    search_->setCurrentIndex(search_->findData(browser_.searchTemplate));
    layout->addRow(tr("Search engine"), search_);
    auto* folder = new QHBoxLayout;
    downloads_ = new QLineEdit(browser_.downloadDirectory, page);
    downloads_->setPlaceholderText(tr("The system's download folder"));
    auto* choose = new QPushButton(tr("Choose…"), page);
    connect(choose, &QPushButton::clicked, this, [this] {
        const QString chosen =
            QFileDialog::getExistingDirectory(this, tr("Download folder"), downloads_->text());
        if (!chosen.isEmpty()) downloads_->setText(chosen);
    });
    folder->addWidget(downloads_, 1);
    folder->addWidget(choose);
    layout->addRow(tr("Downloads"), folder);
    restore_ = new QCheckBox(tr("Open the tabs of the last session at start"), page);
    restore_->setChecked(browser_.restoreSession);
    layout->addRow(restore_);
    scripts_ = new QCheckBox(tr("Allow pages to run JavaScript"), page);
    scripts_->setChecked(browser_.javascriptEnabled);
    layout->addRow(scripts_);
    dangerous_ = new QCheckBox(tr("Warn before opening dangerous sites"), page);
    dangerous_->setChecked(browser_.warnDangerousSites);
    layout->addRow(dangerous_);
    if (const SiteGuard* guard = context_.stores().siteGuard; guard != nullptr) {
        auto* status = note(siteListStatus(), page);
        layout->addRow(status);
        connect(guard, &SiteGuard::changed, status, [this, status] { status->setText(siteListStatus()); });
    }
    return page;
}

QString SettingsDialog::siteListStatus() const {
    const SiteGuard& guard = *context_.stores().siteGuard;
    const QString where = tr("Addresses are compared on this computer and sent to nobody.");
    if (!guard.isEnabled()) return tr("Off: phishing and malware sites open without a warning.");
    if (!guard.updated().isValid())
        return tr("The lists of dangerous sites are not complete yet. AURA tries again every hour.") +
               QLatin1Char(' ') + where;
    return tr("%1 known sites, updated %2.")
               .arg(QLocale().toString(guard.size()),
                    QLocale().toString(guard.updated(), QLocale::ShortFormat)) +
           QLatin1Char(' ') + where;
}

QWidget* SettingsDialog::aiPage() {
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    auto* page = new QWidget(scroll);
    scroll->setWidget(page);
    auto* layout = form(page);

    mode_ = new QComboBox(page);
    mode_->addItem(tr("This device only (Ollama)"), toString(AiMode::Local));
    mode_->addItem(tr("Hybrid: by kind of task"), toString(AiMode::Hybrid));
    mode_->addItem(tr("Cloud (OpenAI)"), toString(AiMode::Cloud));
    mode_->setCurrentIndex(mode_->findData(toString(ai_.mode)));
    layout->addRow(tr("Answers come from"), mode_);

    localModel_ = modelBox(ai_.localModel, tr("First installed model"), page);
    layout->addRow(tr("Local model"), localModel_);
    localStatus_ = note({}, page);
    layout->addRow(QString(), localStatus_);
    cloudModel_ = modelBox(ai_.cloudModel, tr("AURA's default"), page);
    layout->addRow(tr("Cloud model"), cloudModel_);
    cloudStatus_ = note({}, page);
    layout->addRow(QString(), cloudStatus_);

    privateToCloud_ = new QCheckBox(tr("Always allow private content to go to the cloud"), page);
    privateToCloud_->setChecked(ai_.allowPrivateToCloud);
    layout->addRow(privateToCloud_);
    layout->addRow(note(
        tr("Private content is your library, local files, pages on your own network and private windows. "
           "When this is off, AURA asks each time."),
        page));

    auto* routing = new QWidget(page);
    auto* routes = new QFormLayout(routing);
    routes->setContentsMargins(0, 0, 0, 0);
    for (const QString& task : AiSettings::tasks()) {
        auto* box = new QComboBox(routing);
        box->addItem(tr("This device"), QStringLiteral("ollama"));
        box->addItem(tr("OpenAI"), QStringLiteral("openai"));
        box->setCurrentIndex(box->findData(ai_.routing.value(task, AiSettings::defaultRoute(task))));
        routes_.insert(task, box);
        routes->addRow(taskLabel(task), box);
    }
    layout->addRow(tr("In hybrid mode"), routing);
    const auto showRouting = [this, routing, layout] {
        const bool hybrid = mode_->currentData().toString() == toString(AiMode::Hybrid);
        routing->setVisible(hybrid);
        layout->labelForField(routing)->setVisible(hybrid);
    };
    connect(mode_, &QComboBox::currentIndexChanged, this, showRouting);
    showRouting();

    embedding_ = new QComboBox(page);
    embedding_->addItem(tr("Off: find words only"), QString());
    if (!ai_.embeddingModel.isEmpty()) embedding_->addItem(ai_.embeddingModel, ai_.embeddingModel);
    embedding_->setCurrentIndex(embedding_->findData(ai_.embeddingModel));
    layout->addRow(tr("Search by meaning"), embedding_);

    temperature_ = new QDoubleSpinBox(page);
    temperature_->setRange(0, 2);
    temperature_->setSingleStep(0.1);
    temperature_->setValue(ai_.temperature);
    layout->addRow(tr("Temperature"), temperature_);
    maxTokens_ = spin(16, 32768, 128, ai_.maxOutputTokens, tr(" tokens"), page);
    layout->addRow(tr("Longest answer"), maxTokens_);
    contextWindow_ = spin(2048, 1000000, 1024, ai_.contextWindow, tr(" tokens"), page);
    contextWindow_->setToolTip(tr("How much text a local model reads at once. More needs more memory."));
    layout->addRow(tr("Context"), contextWindow_);
    timeout_ = spin(1, 1800, 10, ai_.timeoutSeconds, tr(" s"), page);
    layout->addRow(tr("Give up after"), timeout_);
    return scroll;
}

QWidget* SettingsDialog::agentPage() {
    auto* page = new QWidget(this);
    auto* layout = form(page);
    steps_ = spin(1, 60, 1, browser_.agentMaxSteps, tr(" steps"), page);
    layout->addRow(tr("Stop after"), steps_);
    privateHosts_ = new QLineEdit(browser_.agentPrivateHosts.join(QStringLiteral(", ")), page);
    privateHosts_->setPlaceholderText(tr("None"));
    layout->addRow(tr("Private addresses it may open"), privateHosts_);
    layout->addRow(
        note(tr("The agent cannot open this computer or your network unless you list the address here, for "
                "example localhost:3000."),
             page));
    layout->addRow(note(
        tr("The agent has no access to files, the shell, passwords or cookies. It asks before it submits "
           "forms, presses buttons or types anything you did not write yourself. This cannot be turned off."),
        page));
    return page;
}

QWidget* SettingsDialog::dataPage() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(10);
    layout->addWidget(new QLabel(tr("Delete from this computer:"), page));
    const auto add = [&](const QString& key, const QString& label) {
        auto* box = new QCheckBox(label, page);
        data_.insert(key, box);
        layout->addWidget(box);
    };
    add(QStringLiteral("history"), tr("Browsing history"));
    add(QStringLiteral("site"), tr("Cookies, logins and cache"));
    add(QStringLiteral("downloads"), tr("List of finished downloads (not the files)"));
    add(QStringLiteral("conversations"), tr("Conversations with the assistant"));
    add(QStringLiteral("agent"), tr("Agent tasks and their logs"));
    add(QStringLiteral("library"), tr("The library, including imported PDFs"));
    auto* clear = new QPushButton(tr("Delete…"), page);
    layout->addWidget(clear, 0, Qt::AlignLeft);
    dataNote_ = note({}, page);
    layout->addWidget(dataNote_);
    layout->addStretch(1);
    connect(clear, &QPushButton::clicked, this, &SettingsDialog::clearData);
    return page;
}

void SettingsDialog::showProviders() {
    if (backend_.state() != BackendProcess::State::Ready) {
        const QString text = backend_.state() == BackendProcess::State::Failed
                                 ? backend_.problem()
                                 : tr("The AI backend is not running.");
        localStatus_->setText(text);
        cloudStatus_->setText(text);
        return;
    }
    const ProviderStatus local = catalog_.provider(QStringLiteral("ollama"));
    const ProviderStatus cloud = catalog_.provider(QStringLiteral("openai"));
    localStatus_->setText(!catalog_.isKnown() ? tr("Checking")
                          : local.healthy
                              ? tr("Ollama %1 is running with %2.")
                                    .arg(local.version, counted(local.models.size(), "chat model"))
                              : local.detail);
    offer(localModel_, local.models);
    // The key itself is never shown, only whether there is one and where it is kept.
    QString key = tr("No key. Set OPENAI_API_KEY, or run \"aura --store-openai-key\" in a terminal.");
    if (backend_.keySource() == QLatin1String("environment")) key = tr("Key found in the environment.");
    if (backend_.keySource() == QLatin1String("keychain"))
        key = tr("Key found in the system's credential store.");
    if (backend_.keySource().isEmpty() && cloud.configured) key = tr("The backend has a key.");
    if (cloud.configured && !cloud.healthy && !cloud.detail.isEmpty()) key += QLatin1Char(' ') + cloud.detail;
    cloudStatus_->setText(key);
    offer(cloudModel_, cloud.models);

    const QString chosen = embedding_->currentData().toString();
    QStringList choices;
    for (const QString& model : local.embeddingModels) choices << QStringLiteral("ollama:") + model;
    if (catalog_.hasSentenceTransformers())
        choices << QStringLiteral("sentence-transformers:all-MiniLM-L6-v2");
    for (const QString& choice : std::as_const(choices)) {
        if (embedding_->findData(choice) < 0) embedding_->addItem(choice, choice);
    }
    embedding_->setCurrentIndex(embedding_->findData(chosen));
}

void SettingsDialog::save() {
    ai_.mode = aiModeFromString(mode_->currentData().toString());
    ai_.localModel = localModel_->currentText().trimmed();
    ai_.cloudModel = cloudModel_->currentText().trimmed();
    ai_.embeddingModel = embedding_->currentData().toString();
    ai_.allowPrivateToCloud = privateToCloud_->isChecked();
    ai_.temperature = temperature_->value();
    ai_.maxOutputTokens = maxTokens_->value();
    ai_.contextWindow = contextWindow_->value();
    ai_.timeoutSeconds = timeout_->value();
    for (auto it = routes_.cbegin(); it != routes_.cend(); ++it)
        ai_.routing.insert(it.key(), it.value()->currentData().toString());

    browser_.homePage = home_->text().trimmed();
    browser_.searchTemplate = search_->currentData().toString();
    browser_.downloadDirectory = downloads_->text().trimmed();
    browser_.restoreSession = restore_->isChecked();
    browser_.javascriptEnabled = scripts_->isChecked();
    browser_.warnDangerousSites = dangerous_->isChecked();
    browser_.agentMaxSteps = steps_->value();
    browser_.agentPrivateHosts.clear();
    for (const QString& host : privateHosts_->text().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        if (!host.trimmed().isEmpty()) browser_.agentPrivateHosts << host.trimmed().toLower();
    }
    context_.stores().settings.setAi(ai_);
    context_.stores().settings.setBrowser(browser_);
    accept();
}

void SettingsDialog::clearData() {
    const auto chosen = [this](const char* key) { return data_.value(QLatin1String(key))->isChecked(); };
    if (std::none_of(data_.cbegin(), data_.cend(), [](const QCheckBox* box) { return box->isChecked(); }))
        return;
    if (QMessageBox::question(this, tr("Delete data"),
                              tr("Delete the selected data? This cannot be undone.")) != QMessageBox::Yes)
        return;
    if (chosen("history")) context_.stores().history.clear();
    if (chosen("site")) context_.clearSiteData();
    if (chosen("downloads")) context_.stores().downloads.clearFinished();
    QStringList remote;
    for (const char* key : {"conversations", "agent", "library"}) {
        if (chosen(key)) remote << QStringLiteral("what=") + QLatin1String(key);
    }
    for (QCheckBox* box : std::as_const(data_)) box->setChecked(false);
    if (remote.isEmpty()) {
        dataNote_->setText(tr("Deleted."));
        return;
    }
    dataNote_->setText(tr("Deleting"));
    api_.remove(QStringLiteral("data?") + remote.join(QLatin1Char('&')), this,
                [this](const Expected<QJsonDocument>& reply) {
                    const auto* error = std::get_if<ApiError>(&reply);
                    dataNote_->setText(error != nullptr
                                           ? tr("AI data was not deleted: %1").arg(error->message)
                                           : tr("Deleted."));
                });
}

}  // namespace aura
