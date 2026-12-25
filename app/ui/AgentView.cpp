#include "aura/ui/AgentView.h"

#include "aura/browser/Workspace.h"
#include "aura/common/Text.h"
#include "aura/common/UrlUtils.h"
#include "aura/ui/ErrorCard.h"
#include "aura/ui/MessageList.h"
#include "aura/ui/MessageView.h"
#include "aura/ui/PromptEdit.h"
#include "aura/ui/ProviderButton.h"
#include "aura/ui/Theme.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStyle>
#include <QToolButton>

namespace aura {

using Phase = AgentRunner::Phase;

namespace {

QLabel* label(const QString& text, const char* role, QWidget* parent) {
    auto* widget = new QLabel(breakable(text), parent);
    widget->setTextFormat(Qt::PlainText);  // page titles and model output are never markup here
    widget->setWordWrap(true);
    widget->setTextInteractionFlags(Qt::TextSelectableByMouse);
    if (role != nullptr) widget->setProperty("role", role);
    return widget;
}

}  // namespace

AgentView::AgentView(Workspace& workspace, ProviderCatalog& catalog, QWidget* parent)
    : QWidget(parent),
      workspace_(workspace),
      runner_(workspace.agent()),
      log_(new MessageList(this)),
      empty_(new QLabel(this)),
      status_(new QLabel(this)),
      clock_(new QTimer(this)),
      useTab_(new QCheckBox(tr("May work in the current tab, with my logins"), this)),
      input_(new PromptEdit(this)),
      send_(new QToolButton(this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    empty_->setObjectName(QStringLiteral("emptyState"));
    empty_->setWordWrap(true);
    empty_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    status_->setObjectName(QStringLiteral("statusLine"));
    connect(clock_, &QTimer::timeout, this, &AgentView::showWaitingTime);
    layout->addWidget(empty_, 1);
    layout->addWidget(log_, 1);
    layout->addWidget(status_);

    auto* area = new QWidget(this);
    auto* areaLayout = new QVBoxLayout(area);
    areaLayout->setContentsMargins(12, 6, 12, 10);
    areaLayout->setSpacing(6);
    useTab_->setToolTip(
        tr("Off: the agent only uses tabs it opens itself, in a separate profile without your logins."));
    areaLayout->addWidget(useTab_);
    auto* row = new QHBoxLayout;
    input_->setPlaceholderText(tr("Give the agent a task"));
    input_->setAccessibleName(tr("Task for the agent"));
    send_->setIcon(theme::icon(QStringLiteral("send")));
    row->addWidget(input_, 1);
    row->addWidget(send_, 0, Qt::AlignBottom);
    areaLayout->addLayout(row);
    auto* provider = new ProviderButton(workspace.settings(), catalog, this);
    provider->setTask(QStringLiteral("agent"));
    areaLayout->addWidget(provider, 0, Qt::AlignLeft);
    layout->addWidget(area);

    connect(provider, &ProviderButton::settingsRequested, this, &AgentView::settingsRequested);
    connect(input_, &PromptEdit::submitted, this, &AgentView::start);
    connect(send_, &QToolButton::clicked, this, [this] { runner_.isActive() ? runner_.cancel() : start(); });
    connect(&runner_, &AgentRunner::phaseChanged, this, &AgentView::updatePhase);
    connect(&runner_, &AgentRunner::planReady, this, &AgentView::showPlan);
    connect(&runner_, &AgentRunner::actionStarted, this,
            [this](const AgentAction& action) { currentLine_ = addLine(describe(action)); });
    connect(&runner_, &AgentRunner::actionFinished, this,
            [this](const AgentAction& action, bool ok, const QString& note) {
                if (!currentLine_ || ok) return;
                currentLine_->setText(breakable(describe(action) + tr("\nNot done: %1").arg(note)));
                currentLine_->setProperty("role", "warning");
                currentLine_->style()->unpolish(currentLine_);
                currentLine_->style()->polish(currentLine_);
            });
    connect(&runner_, &AgentRunner::approvalNeeded, this, &AgentView::showApproval);
    connect(&runner_, &AgentRunner::finished, this, &AgentView::showResult);
    connect(&runner_, &AgentRunner::failed, this, &AgentView::showFailure);
    setUnavailable({});
    updatePhase(runner_.phase());
}

QString AgentView::describe(const AgentAction& action) {
    const auto argument = [&action](const char* name) {
        return action.arguments.value(QLatin1String(name)).toVariant().toString();
    };
    const QString& tool = action.tool;
    if (tool == QLatin1String("navigate")) return tr("Open %1").arg(argument("url"));
    if (tool == QLatin1String("create_tab")) return tr("Open in a new tab: %1").arg(argument("url"));
    if (tool == QLatin1String("get_page_content")) return tr("Read the page");
    if (tool == QLatin1String("get_page_title")) return tr("Read the page title");
    if (tool == QLatin1String("get_current_url")) return tr("Check the address");
    if (tool == QLatin1String("extract_links")) return tr("List the links on the page");
    const QString element = action.label.isEmpty() ? argument("ref") : action.label;
    if (tool == QLatin1String("click")) return tr("Click \"%1\"").arg(element);
    if (tool == QLatin1String("fill")) return tr(R"(Type "%2" into "%1")").arg(element, argument("value"));
    if (tool == QLatin1String("scroll")) return tr("Scroll %1").arg(argument("direction"));
    if (tool == QLatin1String("switch_tab")) return tr("Switch to tab %1").arg(argument("tab_id"));
    if (tool == QLatin1String("close_tab")) return tr("Close tab %1").arg(argument("tab_id"));
    return tool;
}

void AgentView::focusInput() {
    input_->setFocus(Qt::ShortcutFocusReason);
}

void AgentView::setUnavailable(const QString& reason) {
    unavailable_ = reason;
    empty_->setText(
        !reason.isEmpty()
            ? reason
            : tr("Give the agent a task, for example: \"Find three official sources on C++ memory "
                 "management, "
                 "compare them and save a report.\"\n\nYou see and approve the plan first. Anything with "
                 "consequences, such as submitting a form, is asked again."));
    empty_->setVisible(log_->count() == 0);
    log_->setVisible(log_->count() > 0);
}

void AgentView::start() {
    const QString text = input_->toPlainText().trimmed();
    if (text.isEmpty() || runner_.isActive()) return;
    if (!unavailable_.isEmpty()) {
        showFailure({QStringLiteral("backend_unreachable"), unavailable_, {}, {}});
        return;
    }
    input_->clear();
    instruction_ = text;
    log_->clear();
    log_->add(new QuestionView(text, this));
    setUnavailable(unavailable_);
    workspace_.startAgent(text, useTab_->isChecked());
    useTab_->setChecked(false);  // permission is given for one task
}

QLabel* AgentView::addLine(const QString& text) {
    QLabel* line = label(text, "dim", this);
    log_->add(line);
    return line;
}

void AgentView::updatePhase(Phase phase) {
    const bool active = runner_.isActive();
    send_->setIcon(theme::icon(active ? QStringLiteral("halt") : QStringLiteral("send")));
    send_->setToolTip(active ? tr("Stop the agent") : tr("Start"));
    send_->setAccessibleName(send_->toolTip());
    input_->setEnabled(!active);
    useTab_->setEnabled(!active);
    if (phase != Phase::AwaitingPlan && phase != Phase::AwaitingAction && question_)
        question_->setEnabled(false);
    QString text;
    switch (phase) {
        case Phase::Planning:
            text = tr("Making a plan");
            break;
        case Phase::AwaitingPlan:
            text = tr("Waiting for you to approve the plan");
            break;
        case Phase::Thinking:
            text = tr("Deciding on the next step");
            break;
        case Phase::AwaitingAction:
            text = tr("Waiting for your decision");
            break;
        case Phase::Acting:
            text = tr("Working in the browser");
            break;
        case Phase::Idle:
        case Phase::Finished:
            break;
    }
    phaseText_ = text;
    phaseTime_.start();
    const bool waitsForModel = phase == Phase::Planning || phase == Phase::Thinking;
    if (waitsForModel) {
        clock_->start(std::chrono::seconds(1));
    } else {
        clock_->stop();
    }
    status_->setText(text);
    status_->setVisible(!text.isEmpty());
}

void AgentView::showWaitingTime() {
    // A local model may need minutes for a report. Without a sign of life that looks like a hang.
    const qint64 seconds = phaseTime_.elapsed() / 1000;
    if (seconds < 5) return;
    const QString text = runner_.phase() == AgentRunner::Phase::Thinking && seconds >= 30
                             ? tr("Still working on the next step or the report")
                             : phaseText_;
    status_->setText(
        QStringLiteral("%1 · %2:%3").arg(text).arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0')));
}

void AgentView::showPlan(const AgentTurn& turn) {
    auto* card = new QFrame(this);
    card->setProperty("card", true);
    auto* layout = new QVBoxLayout(card);
    layout->addWidget(label(turn.goal.isEmpty() ? tr("Plan") : turn.goal, "heading", card));
    int number = 0;
    for (const AgentPlanStep& step : turn.plan) {
        layout->addWidget(label(QStringLiteral("%1. %2").arg(++number).arg(step.description), nullptr, card));
        if (!step.url.isEmpty()) layout->addWidget(label(step.url, "small", card));
    }
    layout->addWidget(
        label(tr("With this plan you allow the agent to open and read web pages."), "small", card));
    auto* row = new QHBoxLayout;
    auto* go = new QPushButton(tr("Approve plan"), card);
    go->setProperty("primary", true);
    auto* no = new QPushButton(tr("Cancel"), card);
    connect(go, &QPushButton::clicked, &runner_, &AgentRunner::approvePlan);
    connect(no, &QPushButton::clicked, &runner_, &AgentRunner::cancel);
    row->addWidget(go);
    row->addWidget(no);
    row->addStretch(1);
    layout->addLayout(row);
    question_ = card;
    log_->add(card);
    emit attentionNeeded();
}

void AgentView::showApproval(const AgentAction& action, const QString& reason) {
    auto* card = new QFrame(this);
    card->setProperty("notice", true);
    auto* layout = new QVBoxLayout(card);
    layout->addWidget(label(tr("Allow this?"), "heading", card));
    layout->addWidget(label(describe(action), nullptr, card));
    layout->addWidget(label(reason, "warning", card));
    if (!action.reason.isEmpty())
        layout->addWidget(label(tr("The agent says: %1").arg(action.reason), "small", card));
    auto* row = new QHBoxLayout;
    // "Deny" comes first and neither is a default button: a stray Return approves nothing.
    auto* no = new QPushButton(tr("Deny"), card);
    auto* yes = new QPushButton(tr("Allow once"), card);
    for (QPushButton* button : {no, yes}) {
        button->setAutoDefault(false);
        row->addWidget(button);
    }
    connect(no, &QPushButton::clicked, &runner_, [this] { runner_.answerApproval(false); });
    connect(yes, &QPushButton::clicked, &runner_, [this] { runner_.answerApproval(true); });
    row->addStretch(1);
    layout->addLayout(row);
    question_ = card;
    log_->add(card);
    emit attentionNeeded();
}

void AgentView::showResult(const AgentTurn& turn) {
    if (error_) error_->deleteLater();
    if (turn.status == QLatin1String("cancelled")) {
        addLine(tr("Stopped."));
        return;
    }
    if (turn.status == QLatin1String("failed")) {
        log_->add(new ErrorCard(turn.message.isEmpty() ? tr("The agent could not finish.") : turn.message, {},
                                this));
    }
    if (turn.result.isEmpty()) return;
    Answer answer;
    answer.text = turn.result;
    answer.provider = turn.provider;
    answer.model = turn.model;
    answer.sources = turn.sources;
    answer.warnings = turn.warnings;
    for (const SourceRef& source : turn.sources) answer.citations << source.id;
    auto* view = new AnswerView(this);
    connect(view, &AnswerView::sourceActivated, this,
            [this](const SourceRef& source) { workspace_.showSource(source); });
    connect(view, &AnswerView::linkActivated, this, &AgentView::linkRequested);
    connect(view, &AnswerView::saveRequested, view, [this, view] {
        workspace_.assistant().saveAnswer(view->answer(), instruction_,
                                          [view = QPointer(view)](const QString& text, bool) {
                                              if (view) view->showNote(text);
                                          });
    });
    log_->add(view);
    view->finish(answer);
    if (!turn.savedDocumentId.isEmpty()) {
        view->showNote(tr("Saved to your library"));
        emit workspace_.assistant().librarySaved();
    }
}

void AgentView::showFailure(const ApiError& error) {
    QList<ErrorCard::Choice> choices;
    const auto again = [this](auto run) {
        return [this, run] {
            if (error_) error_->deleteLater();
            run();
        };
    };
    if (error.isConnection()) {
        choices.append({tr("Restart the AI backend"), again([this] { emit retryBackendRequested(); }), true});
    }
    if (runner_.isActive()) {
        choices.append({tr("Try again"), again([this] { runner_.retry(); })});
        if (error.fallback) {
            const QString label =
                error.fallback->sendsDataOffDevice
                    ? tr("Continue with %1. Sends the pages read to OpenAI").arg(error.fallback->model)
                    : tr("Continue with %1 on this device").arg(error.fallback->model);
            choices.append({label, again([this, provider = error.fallback->provider] {
                                runner_.retry(workspace_.settings().ai().toJson(provider));
                            })});
        }
        if (error.code == QLatin1String("privacy_consent_required")) {
            choices.append({tr("Allow for this task"), again([this] {
                                QJsonObject ai = workspace_.settings().ai().toJson();
                                ai.insert(QStringLiteral("allow_private_to_cloud"), true);
                                runner_.retry(ai);
                            })});
        }
        choices.append({tr("Stop"), again([this] { runner_.cancel(); })});
    }
    error_ = new ErrorCard(error.message, choices, this);
    log_->add(error_);
    setUnavailable(unavailable_);
    clock_->stop();
    status_->hide();
    emit attentionNeeded();
}

}  // namespace aura
