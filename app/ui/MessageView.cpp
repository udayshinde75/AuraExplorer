#include "aura/ui/MessageView.h"

#include "aura/common/Text.h"
#include "aura/common/UrlUtils.h"
#include "aura/ui/Theme.h"

#include <QAbstractTextDocumentLayout>
#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextList>
#include <QTextTable>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace aura {

QString providerLabel(const QString& provider, const QString& model) {
    const QString where =
        provider == QLatin1String("openai") ? QObject::tr("OpenAI (cloud)") : QObject::tr("On this device");
    return model.isEmpty() ? where : QStringLiteral("%1 · %2").arg(where, model);
}

void openUnlistedLink(QWidget* parent, const QUrl& url, std::function<void()> open) {
    if (!url::isWeb(url)) return;
    auto* box = new QMessageBox(QMessageBox::Warning, QObject::tr("Open this address?"),
                                QObject::tr("The model wrote this address. It is not one of the sources."),
                                QMessageBox::Open | QMessageBox::Cancel, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setTextFormat(Qt::PlainText);
    // The encoded form shows letters that only look like others.
    box->setInformativeText(QString::fromLatin1(url.toEncoded()).left(300));
    box->setDefaultButton(QMessageBox::Cancel);
    QObject::connect(box, &QDialog::finished, parent, [open = std::move(open)](int result) {
        if (result == QMessageBox::Open) open();
    });
    box->open();
}

// ---- MarkdownView ----------------------------------------------------------------------------------------

MarkdownView::MarkdownView(QWidget* parent) : QTextBrowser(parent) {
    setOpenLinks(false);
    setFrameShape(QFrame::NoFrame);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    viewport()->setAutoFillBackground(false);
}

QString MarkdownView::linkCitations(const QString& markdown) {
    static const QRegularExpression code(QStringLiteral("```.*?(?:```|\\z)|`[^`\\n]+`"),
                                         QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression mark(QStringLiteral("\\[(\\d{1,3})\\](?!\\()"));
    const QString link = QStringLiteral("[\\[\\1\\]](cite:\\1)");
    QString result;
    qsizetype position = 0;
    auto matches = code.globalMatch(markdown);
    while (matches.hasNext()) {
        const auto match = matches.next();
        result += markdown.mid(position, match.capturedStart() - position).replace(mark, link);
        result += match.captured();
        position = match.capturedEnd();
    }
    return result + markdown.mid(position).replace(mark, link);
}

void MarkdownView::setContent(const QString& markdown) {
    // Built apart from the widget: with a live layout, every block that Markdown adds lays out the document
    // again, and a long answer takes minutes instead of milliseconds.
    auto* fresh = new QTextDocument(this);
    fresh->setDefaultFont(font());
    fresh->setDocumentMargin(0);
    fresh->setIndentWidth(18);
    fresh->setUndoRedoEnabled(false);
    fresh->setDefaultStyleSheet(theme::documentCss());
    fresh->setMarkdown(linkCitations(markdown),
                       QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub) |
                           QTextDocument::MarkdownNoHTML);
    const QList<QTextFrame*> frames = fresh->rootFrame()->childFrames();
    for (QTextFrame* frame : frames) {
        if (auto* table = qobject_cast<QTextTable*>(frame)) {
            QTextTableFormat format = table->format();
            format.setBorderCollapse(true);
            format.setBorder(1);
            format.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
            format.setBorderBrush(theme::color(QStringLiteral("line")));
            format.setCellPadding(5);
            table->setFormat(format);
        }
    }
    // Markdown comes without spacing between paragraphs.
    QTextCursor cursor(fresh);
    cursor.beginEditBlock();
    for (QTextBlock block = fresh->begin(); block.isValid(); block = block.next()) {
        const bool code = block.blockFormat().hasProperty(QTextFormat::BlockCodeFence) ||
                          block.blockFormat().nonBreakableLines();
        const bool inTable = QTextCursor(block).currentTable() != nullptr;
        QTextBlockFormat format;
        format.setLineHeight(code ? 115 : 128, QTextBlockFormat::ProportionalHeight);
        format.setTopMargin(block.blockFormat().headingLevel() > 0 && block.blockNumber() > 0 ? 8 : 0);
        format.setBottomMargin(code || inTable ? 0 : block.textList() != nullptr ? 3 : 7);
        cursor.setPosition(block.position());
        cursor.mergeBlockFormat(format);
        if (const int level = block.blockFormat().headingLevel(); level > 0) {
            // The sizes Markdown headings get by default are made for whole pages, not for a side panel.
            QTextCharFormat heading;
            heading.setProperty(QTextFormat::FontSizeAdjustment, 0);
            heading.setProperty(QTextFormat::FontPixelSize, level <= 2 ? 15 : 13);
            heading.setFontWeight(QFont::DemiBold);
            cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            cursor.mergeCharFormat(heading);
        }
    }
    cursor.endEditBlock();
    const QPointer<QTextDocument> old = document();
    setDocument(fresh);
    if (old != nullptr && old->parent() == this) delete old;
    fitHeight();
}

QVariant MarkdownView::loadResource(int, const QUrl&) {
    return {};
}  // an image address could leak data

void MarkdownView::fitHeight() {
    document()->setTextWidth(viewport()->width());
    const int height = int(std::ceil(document()->documentLayout()->documentSize().height())) + 2;
    if (height != this->height()) setFixedHeight(height);
}

void MarkdownView::resizeEvent(QResizeEvent* event) {
    QTextBrowser::resizeEvent(event);
    fitHeight();
}

void MarkdownView::wheelEvent(QWheelEvent* event) {
    event->ignore();
}  // the conversation scrolls, not the message

// ---- QuestionView ----------------------------------------------------------------------------------------

QuestionView::QuestionView(const QString& text, QWidget* parent) : QFrame(parent) {
    setObjectName(QStringLiteral("userBubble"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(11, 8, 11, 8);
    auto* label = new QLabel(text, this);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(label);
}

// ---- AnswerView ------------------------------------------------------------------------------------------

AnswerView::AnswerView(QWidget* parent)
    : QFrame(parent),
      header_(new QLabel(this)),
      body_(new MarkdownView(this)),
      warnings_(new QLabel(this)),
      sourcesToggle_(new QToolButton(this)),
      sources_(new QWidget(this)),
      sourcesLayout_(new QVBoxLayout(sources_)),
      actions_(new QWidget(this)),
      note_(new QLabel(this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 0, 2, 4);
    layout->setSpacing(6);
    header_->setProperty("role", "small");
    header_->setTextFormat(Qt::PlainText);
    header_->hide();
    warnings_->setProperty("role", "warning");
    warnings_->setWordWrap(true);
    warnings_->setTextFormat(Qt::PlainText);
    warnings_->hide();
    sourcesToggle_->setCheckable(true);
    sourcesToggle_->hide();
    sources_->hide();
    sourcesLayout_->setContentsMargins(0, 0, 0, 0);
    sourcesLayout_->setSpacing(4);
    note_->setProperty("role", "small");
    note_->setTextFormat(Qt::PlainText);

    auto* actionsLayout = new QHBoxLayout(actions_);
    actionsLayout->setContentsMargins(0, 0, 0, 0);
    actionsLayout->setSpacing(2);
    const auto addAction = [this, actionsLayout](const QString& icon, const QString& tip) {
        auto* button = new QToolButton(actions_);
        button->setIcon(theme::icon(icon));
        button->setToolTip(tip);
        button->setAccessibleName(tip);
        actionsLayout->addWidget(button);
        return button;
    };
    connect(addAction(QStringLiteral("copy"), tr("Copy")), &QToolButton::clicked, this, [this] {
        QGuiApplication::clipboard()->setText(text_);
        showNote(tr("Copied"));
    });
    connect(addAction(QStringLiteral("save"), tr("Save to library")), &QToolButton::clicked, this,
            &AnswerView::saveRequested);
    actionsLayout->addWidget(note_, 1);
    actions_->hide();

    layout->addWidget(header_);
    layout->addWidget(body_);
    layout->addWidget(warnings_);
    layout->addWidget(sourcesToggle_, 0, Qt::AlignLeft);
    layout->addWidget(sources_);
    layout->addWidget(actions_);

    renderTimer_.setSingleShot(true);
    renderTimer_.setInterval(60);
    connect(&renderTimer_, &QTimer::timeout, this, &AnswerView::render);
    connect(sourcesToggle_, &QToolButton::toggled, this, [this](bool open) {
        sources_->setVisible(open);
        emit resized();
    });
    connect(body_, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
        if (url.scheme() != QLatin1String("cite")) {
            const auto& sources = answer_.sources;
            const bool listed = std::any_of(sources.begin(), sources.end(), [&url](const SourceRef& source) {
                return QUrl(source.url) == url;
            });
            if (listed) {
                emit linkActivated(url);
            } else {
                openUnlistedLink(this, url, [this, url] { emit linkActivated(url); });
            }
            return;
        }
        const int id = url.path().toInt();
        for (const SourceRef& source : std::as_const(answer_.sources)) {
            if (source.id == id) emit sourceActivated(source);
        }
    });
}

void AnswerView::setMeta(const Answer& meta) {
    answer_ = meta;
    if (!meta.provider.isEmpty()) {
        header_->setText(providerLabel(meta.provider, meta.model));
        header_->show();
    }
}

void AnswerView::append(const QString& text) {
    text_ += text;
    // Rendering the whole answer for every token would be quadratic. Text is collected and drawn a few times
    // a second, less often the longer drawing takes.
    if (!renderTimer_.isActive()) renderTimer_.start();
}

void AnswerView::render() {
    QElapsedTimer timer;
    timer.start();
    body_->setContent(text_);
    renderTimer_.setInterval(std::clamp(int(timer.elapsed()) * 6, 60, 1500));
    emit resized();
}

void AnswerView::finish(const Answer& answer) {
    renderTimer_.stop();
    setMeta(answer);
    text_ = answer.text;
    render();
    warnings_->setText(answer.warnings.join(QLatin1Char('\n')));
    warnings_->setVisible(!answer.warnings.isEmpty());
    showSources();
    actions_->show();
    if (answer.totalMs > 0) {
        note_->setText(tr("%1 s, first words after %2 s")
                           .arg(answer.totalMs / 1000, 0, 'f', 1)
                           .arg(answer.firstTokenMs / 1000, 0, 'f', 1));
    }
    emit resized();
}

void AnswerView::markStopped() {
    renderTimer_.stop();
    answer_.text = text_;
    render();
    showSources();
    actions_->setVisible(!text_.isEmpty());
    showNote(tr("Stopped"));
}

void AnswerView::showNote(const QString& text) {
    note_->setText(text);
}

void AnswerView::showSources() {
    if (answer_.sources.isEmpty()) return;
    // Citations the model made come first in importance. If it made none, that is said plainly instead of
    // presenting everything it was given as if it had been cited.
    const bool cited = !answer_.citations.isEmpty();
    QList<SourceRef> listed;
    for (const SourceRef& source : std::as_const(answer_.sources)) {
        if (!cited || answer_.citations.contains(source.id)) listed << source;
    }
    sourcesToggle_->setText(
        cited ? tr("%1 cited").arg(counted(listed.size(), "source"))
              : tr("No citations. The model was given %1").arg(counted(listed.size(), "passage")));
    sourcesToggle_->show();
    for (const SourceRef& source : std::as_const(listed)) {
        QString label = QStringLiteral("[%1] %2").arg(source.id).arg(source.title);
        if (source.page) label += tr(", page %1").arg(*source.page);
        if (!source.heading.isEmpty()) label += QStringLiteral(" › %1").arg(source.heading);
        if (answer_.weakCitations.contains(source.id)) label += tr(" (weak match, check it)");
        auto* button = new QPushButton(sources_);
        button->setProperty("chip", true);
        button->setText(button->fontMetrics()
                            .elidedText(label, Qt::ElideRight, 330)
                            .replace(QLatin1Char('&'), QLatin1String("&&")));
        button->setToolTip(QStringLiteral("<p>%1</p><p>%2</p>")
                               .arg(source.url.toHtmlEscaped(), source.excerpt.toHtmlEscaped()));
        connect(button, &QPushButton::clicked, this, [this, source] { emit sourceActivated(source); });
        sourcesLayout_->addWidget(button, 0, Qt::AlignLeft);
    }
}

}  // namespace aura
