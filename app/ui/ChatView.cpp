#include "aura/ui/ChatView.h"

#include "aura/browser/Workspace.h"
#include "aura/common/UrlUtils.h"
#include "aura/ui/ElidedLabel.h"
#include "aura/ui/ErrorCard.h"
#include "aura/ui/MessageList.h"
#include "aura/ui/MessageView.h"
#include "aura/ui/PromptEdit.h"
#include "aura/ui/ProviderButton.h"
#include "aura/ui/TabPicker.h"
#include "aura/ui/Theme.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QToolButton>

namespace aura {

using Scope = AssistantSession::Scope;

ChatView::ChatView(Workspace& workspace, ProviderCatalog& catalog, QWidget* parent)
    : QWidget(parent),
      workspace_(workspace),
      session_(workspace.assistant()),
      messages_(new MessageList(this)),
      empty_(new QLabel(this)),
      status_(new QLabel(this)),
      contextLabel_(new ElidedLabel(this)),
      scope_(new QToolButton(this)),
      input_(new PromptEdit(this)),
      send_(new QToolButton(this)),
      provider_(new ProviderButton(workspace.settings(), catalog, this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    empty_->setObjectName(QStringLiteral("emptyState"));
    empty_->setWordWrap(true);
    empty_->setTextFormat(Qt::PlainText);
    empty_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    status_->setObjectName(QStringLiteral("statusLine"));
    status_->setTextFormat(Qt::PlainText);
    status_->hide();
    layout->addWidget(empty_, 1);
    layout->addWidget(messages_, 1);
    layout->addWidget(status_);
    layout->addWidget(createChips());
    layout->addWidget(createInput());

    connect(provider_, &ProviderButton::settingsRequested, this, &ChatView::settingsRequested);
    connect(&workspace_.navigation(), &NavigationController::stateChanged, this, &ChatView::updateContext);
    connect(&session_, &AssistantSession::scopeChanged, this, &ChatView::updateContext);
    connect(&session_, &AssistantSession::busyChanged, this, [this](bool busy) {
        send_->setIcon(theme::icon(busy ? QStringLiteral("halt") : QStringLiteral("send")));
        send_->setToolTip(busy ? tr("Stop") : tr("Send"));
        send_->setAccessibleName(send_->toolTip());
        if (!busy) showStatus({});
    });
    connect(&session_, &AssistantSession::questionAsked, this, [this](const QString& text) {
        lastQuestion_ = text;
        question_ = new QuestionView(text, this);
        messages_->add(question_);
        updateEmptyState();
    });
    connect(&session_, &AssistantSession::statusChanged, this, &ChatView::showStatus);
    connect(&session_, &AssistantSession::answerStarted, this, [this](const Answer& meta) {
        answer_ = addAnswer();
        answer_->setMeta(meta);
    });
    connect(&session_, &AssistantSession::tokenReceived, this, [this](const QString& text) {
        showStatus({});
        if (answer_) answer_->append(text);
    });
    connect(&session_, &AssistantSession::answerFinished, this, [this](const Answer& answer) {
        if (!answer_) answer_ = addAnswer();
        answer_->finish(answer);
    });
    connect(&session_, &AssistantSession::answerStopped, this, [this] {
        if (answer_ && answer_->answer().text.isEmpty()) answer_->markStopped();
    });
    connect(&session_, &AssistantSession::failed, this, &ChatView::showError);
    connect(&session_, &AssistantSession::conversationReset, this, [this] {
        messages_->clear();
        lastQuestion_.clear();
        repeat_ = nullptr;
        updateEmptyState();
    });
    connect(&session_, &AssistantSession::conversationLoaded, this, &ChatView::loadConversation);
    updateContext();
    updateEmptyState();
}

QWidget* ChatView::createChips() {
    auto* row = new QWidget(this);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(12, 6, 12, 2);
    layout->setSpacing(6);
    const auto chip = [&](const QString& text, const QString& tip, auto run) {
        auto* button = new QPushButton(text, row);
        button->setProperty("chip", true);
        button->setToolTip(tip);
        button->setFocusPolicy(Qt::TabFocus);
        connect(button, &QPushButton::clicked, this, run);
        layout->addWidget(button);
        return button;
    };
    chip(tr("Summarize"), tr("Short summary of this page"),
         [this] { summarize(QStringLiteral("short"), tr("Summarize this page")); });
    chip(tr("Key points"), tr("The main statements, as a list"),
         [this] { summarize(QStringLiteral("key_points"), tr("Key points of this page")); });
    chip(tr("Explain"), tr("Explain the text selected on the page"),
         [this] { summarize(QStringLiteral("explain"), tr("Explain the selected text"), true); });
    chip(tr("Compare…"), tr("Compare tabs that you choose"), [this] { compareTabs(); });
    auto* more = chip(tr("More"), tr("More actions"), [] {});
    auto* menu = new QMenu(more);
    menu->addAction(tr("Detailed summary"), this,
                    [this] { summarize(QStringLiteral("detailed"), tr("Detailed summary of this page")); });
    menu->addAction(tr("Technical summary"), this,
                    [this] { summarize(QStringLiteral("technical"), tr("Technical summary of this page")); });
    menu->addAction(tr("Technical terms"), this, [this] {
        summarize(QStringLiteral("terminology"), tr("Explain the technical terms on this page"));
    });
    menu->addAction(tr("Pros and cons"), this, [this] {
        summarize(QStringLiteral("pros_cons"), tr("Pros and cons according to this page"));
    });
    menu->addSeparator();
    menu->addAction(tr("Research across tabs…"), this, &ChatView::researchTabs);
    menu->addSeparator();
    menu->addAction(tr("Save page to library"), this, &ChatView::savePage);
    menu->addAction(tr("Save selection to library"), this, &ChatView::saveSelection);
    more->setMenu(menu);
    layout->addStretch(1);
    return row;
}

QWidget* ChatView::createInput() {
    auto* area = new QWidget(this);
    auto* layout = new QVBoxLayout(area);
    layout->setContentsMargins(12, 4, 12, 10);
    layout->setSpacing(4);

    auto* contextRow = new QHBoxLayout;
    scope_->setPopupMode(QToolButton::InstantPopup);
    scope_->setAccessibleName(tr("What questions are about"));
    auto* scopes = new QMenu(scope_);
    const auto addScope = [this, scopes](const QString& label, Scope scope) {
        scopes->addAction(label, this, [this, scope] { session_.setScope(scope); });
    };
    addScope(tr("This page"), Scope::Page);
    addScope(tr("My library"), Scope::Library);
    addScope(tr("Nothing in particular (no page is sent)"), Scope::General);
    scope_->setMenu(scopes);
    contextLabel_->setProperty("role", "small");
    contextRow->addWidget(scope_);
    contextRow->addWidget(contextLabel_, 1);
    layout->addLayout(contextRow);

    auto* inputRow = new QHBoxLayout;
    input_->setAccessibleName(tr("Question"));
    input_->setPlaceholderText(tr("Ask a question"));
    send_->setIcon(theme::icon(QStringLiteral("send")));
    send_->setToolTip(tr("Send"));
    send_->setAccessibleName(tr("Send"));
    inputRow->addWidget(input_, 1);
    inputRow->addWidget(send_, 0, Qt::AlignBottom);
    layout->addLayout(inputRow);
    layout->addWidget(provider_, 0, Qt::AlignLeft);

    connect(input_, &PromptEdit::submitted, this, &ChatView::submit);
    connect(send_, &QToolButton::clicked, this, [this] {
        if (session_.isBusy()) {
            session_.stop();
        } else {
            submit();
        }
    });
    return area;
}

void ChatView::focusInput() {
    input_->setFocus(Qt::ShortcutFocusReason);
}

void ChatView::run(std::function<void()> request) {
    if (session_.isBusy()) return;
    if (!unavailable_.isEmpty()) {
        showError({QStringLiteral("backend_unreachable"), unavailable_, {}, {}});
        return;
    }
    if (error_) error_->setEnabled(false);
    answer_.clear();
    repeat_ = std::move(request);
    repeat_();
}

void ChatView::submit() {
    const QString text = input_->toPlainText().trimmed();
    if (text.isEmpty() || session_.isBusy() || !unavailable_.isEmpty()) {
        if (!text.isEmpty() && !unavailable_.isEmpty()) run({});
        return;  // the text stays in the field
    }
    input_->clear();
    ask(text);
}

void ChatView::ask(const QString& question) {
    run([this, question] { session_.ask(question); });
}

void ChatView::summarize(const QString& style, const QString& label, bool selectionOnly) {
    run([this, style, label, selectionOnly] { session_.summarize(style, label, selectionOnly); });
}

void ChatView::compareTabs() {
    TabPicker picker(workspace_.tabs(), TabPicker::Purpose::Compare, this);
    if (picker.exec() != QDialog::Accepted) return;
    run([this, ids = picker.selected(), text = picker.text()] { session_.compare(ids, text); });
}

void ChatView::researchTabs() {
    TabPicker picker(workspace_.tabs(), TabPicker::Purpose::Research, this);
    if (picker.exec() != QDialog::Accepted) return;
    run([this, ids = picker.selected(), text = picker.text()] { session_.research(ids, text); });
}

void ChatView::savePage() {
    showStatus(tr("Saving"));
    session_.savePage([this](const QString& message, bool) { showStatus(message); });
}

void ChatView::saveSelection() {
    session_.saveSelection([this](const QString& message, bool) { showStatus(message); });
}

void ChatView::setUnavailable(const QString& reason) {
    unavailable_ = reason;
    updateEmptyState();
}

AnswerView* ChatView::addAnswer() {
    auto* view = new AnswerView(this);
    connect(view, &AnswerView::sourceActivated, this, &ChatView::showSource);
    connect(view, &AnswerView::linkActivated, this, &ChatView::linkRequested);
    connect(view, &AnswerView::saveRequested, view, [this, view, title = lastQuestion_] {
        session_.saveAnswer(view->answer(), title, [view = QPointer(view)](const QString& message, bool) {
            if (view) view->showNote(message);
        });
    });
    messages_->add(view);
    updateEmptyState();
    return view;
}

void ChatView::showSource(const SourceRef& source) {
    if (!workspace_.showSource(source) && !source.documentId.isEmpty())
        emit documentRequested(source.documentId);
}

void ChatView::showError(const ApiError& error) {
    showStatus({});
    if (answer_) {
        if (answer_->text().isEmpty()) {
            answer_->deleteLater();
        } else {
            answer_->markStopped();
            answer_->showNote(tr("Incomplete"));
        }
        answer_.clear();
    }
    QString message = error.message;
    QList<ErrorCard::Choice> choices;
    const auto again = [this](auto request) {
        return [this, request] {
            if (error_) error_->deleteLater();
            request();
        };
    };
    if (error.code == QLatin1String("pdf_not_imported")) {
        choices.append({tr("Import this PDF"),
                        [this] {
                            showStatus(tr("Importing"));
                            session_.importCurrentPdf([this](const QString& text, bool ok) {
                                showStatus(text);
                                if (error_) error_->deleteLater();
                                if (!ok) {
                                    showError({QStringLiteral("import_failed"), text, {}, {}});
                                } else if (repeat_) {
                                    if (question_) question_->deleteLater();
                                    repeat_();
                                }
                            });
                        },
                        true});
    } else if (error.code == QLatin1String("privacy_consent_required")) {
        choices.append({tr("Send it to OpenAI this once"), again([this] { session_.retryWithConsent(); })});
    } else if (error.isConnection() || !unavailable_.isEmpty()) {
        choices.append({tr("Restart the AI backend"), again([this] { emit retryBackendRequested(); }), true});
    } else if (error.code.startsWith(QLatin1String("provider_")) ||
               error.code == QLatin1String("model_not_found")) {
        choices.append({tr("Try again"), again([this] { session_.retry(); })});
        if (error.fallback) {
            // Switching is the user's decision, and the button says where the content would go.
            const QString label =
                error.fallback->sendsDataOffDevice
                    ? tr("Use %1 instead. Sends this content to OpenAI").arg(error.fallback->model)
                    : tr("Use %1 on this device instead").arg(error.fallback->model);
            choices.append({label, again([this, provider = error.fallback->provider] {
                                session_.retryWith(provider);
                            })});
        }
        choices.append({tr("AI settings"), [this] {
                            if (error_) error_->setEnabled(true);
                            emit settingsRequested();
                        }});
    }
    if (!error.requestId.isEmpty() && error.code == QLatin1String("internal"))
        message += tr(" (request %1)").arg(error.requestId);
    error_ = new ErrorCard(message, choices, this);
    messages_->add(error_);
    updateEmptyState();
}

void ChatView::loadConversation(const QJsonObject& conversation) {
    const QJsonArray messages = conversation.value(QStringLiteral("messages")).toArray();
    for (const QJsonValue& value : messages) {
        const QJsonObject message = value.toObject();
        const QString content = message.value(QStringLiteral("content")).toString();
        if (message.value(QStringLiteral("role")).toString() == QLatin1String("user")) {
            lastQuestion_ = content;
            messages_->add(new QuestionView(content, this));
            continue;
        }
        Answer answer;
        answer.text = content;
        answer.provider = message.value(QStringLiteral("provider")).toString();
        answer.model = message.value(QStringLiteral("model")).toString();
        answer.sources = sourcesFromJson(message.value(QStringLiteral("sources")).toArray());
        for (const SourceRef& source : std::as_const(answer.sources)) {
            if (content.contains(QStringLiteral("[%1]").arg(source.id))) answer.citations << source.id;
        }
        AnswerView* view = addAnswer();
        view->finish(answer);
        if (message.value(QStringLiteral("status")).toString() != QLatin1String("complete"))
            view->showNote(tr("Incomplete"));
    }
    updateEmptyState();
}

void ChatView::updateContext() {
    const Tab* tab = workspace_.tabs().current();
    const bool page = tab != nullptr && !url::isInternal(tab->url());
    switch (session_.scope()) {
        case Scope::Page:
            scope_->setText(tr("This page ▾"));
            contextLabel_->setText(page ? tab->title() : tr("No page is open"));
            break;
        case Scope::Library:
            scope_->setText(tr("My library ▾"));
            contextLabel_->setText(tr("Answers from what you saved"));
            break;
        case Scope::General:
            scope_->setText(tr("General ▾"));
            contextLabel_->setText(tr("No page is sent"));
            break;
    }
    contextLabel_->setToolTip(page ? url::forDisplay(tab->url()) : QString());
    provider_->setTask(session_.scope() == Scope::Library ? QStringLiteral("documents")
                                                          : QStringLiteral("chat"));
}

void ChatView::updateEmptyState() {
    const bool empty = messages_->count() == 0;
    empty_->setVisible(empty);
    messages_->setVisible(!empty);
    empty_->setText(
        !unavailable_.isEmpty()
            ? unavailable_ + QLatin1Char('\n') + tr("Everything else in the browser works without it.")
            : tr("Ask about the page you are reading. Answers cite the passages they come from.\n\n"
                 "The text of the page is only sent when you ask something."));
}

void ChatView::showStatus(const QString& text) {
    status_->setText(text);
    status_->setVisible(!text.isEmpty());
}

}  // namespace aura
