#include "aura/ui/LibraryDialog.h"

#include "aura/browser/Workspace.h"
#include "aura/common/Text.h"
#include "aura/common/UrlUtils.h"
#include "aura/ui/MessageView.h"
#include "aura/ui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTextLayout>
#include <QTimer>

namespace aura {

namespace {

QString kindLabel(const QString& kind) {
    if (kind == QLatin1String("webpage")) return LibraryDialog::tr("Web page");
    if (kind == QLatin1String("pdf")) return LibraryDialog::tr("PDF");
    if (kind == QLatin1String("selection")) return LibraryDialog::tr("Selection");
    if (kind == QLatin1String("ai_response")) return LibraryDialog::tr("AI answer");
    return LibraryDialog::tr("Research");
}

QString string(const QJsonObject& json, const char* key) {
    return json.value(QLatin1String(key)).toString();
}

enum Role { kId = Qt::UserRole, kAbout, kSnippet };

/// A result: the title, what it is, and the passage that matches in up to two lines.
class ResultDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const int lines = index.data(kSnippet).toString().isEmpty() ? 2 : 4;
        return {0, lines * option.fontMetrics.lineSpacing() + 2 * kMargin + kGap * (lines / 2)};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        QStyleOptionViewItem box = option;
        initStyleOption(&box, index);
        box.text.clear();
        const QWidget* widget = option.widget;
        widget->style()->drawControl(QStyle::CE_ItemViewItem, &box, painter, widget);

        painter->save();
        const int line = option.fontMetrics.lineSpacing();
        QRect rect = option.rect.adjusted(kMargin, kMargin, -kMargin, -kMargin);
        QFont strong = option.font;
        strong.setWeight(QFont::DemiBold);
        painter->setFont(strong);
        painter->setPen(theme::color(QStringLiteral("text")));
        painter->drawText(rect.x(), rect.y(), rect.width(), line, Qt::AlignLeft | Qt::AlignVCenter,
                          QFontMetrics(strong).elidedText(index.data(Qt::DisplayRole).toString(),
                                                          Qt::ElideRight, rect.width()));
        painter->setFont(option.font);
        painter->setPen(theme::color(QStringLiteral("dim")));
        rect.translate(0, line);
        painter->drawText(rect.x(), rect.y(), rect.width(), line, Qt::AlignLeft | Qt::AlignVCenter,
                          index.data(kAbout).toString());
        rect.translate(0, line + kGap);
        QTextLayout layout(index.data(kSnippet).toString(), option.font);
        layout.beginLayout();
        for (int i = 0; i < 2; ++i) {
            QTextLine row = layout.createLine();
            if (!row.isValid()) break;
            row.setLineWidth(rect.width());
            QString text = layout.text().mid(row.textStart());
            if (i == 0) text.truncate(row.textLength());
            painter->drawText(rect.x(), rect.y() + i * line, rect.width(), line,
                              Qt::AlignLeft | Qt::AlignVCenter,
                              option.fontMetrics.elidedText(text, Qt::ElideRight, rect.width()));
        }
        layout.endLayout();
        painter->restore();
    }

private:
    static constexpr int kMargin = 9;
    static constexpr int kGap = 3;
};

}  // namespace

LibraryDialog::LibraryDialog(Workspace& workspace, QWidget* parent)
    : QDialog(parent),
      workspace_(workspace),
      search_(new QLineEdit(this)),
      kind_(new QComboBox(this)),
      field_(new QComboBox(this)),
      meaning_(new QCheckBox(tr("By meaning"), this)),
      list_(new QListWidget(this)),
      title_(new QLabel(this)),
      details_(new QLabel(this)),
      preview_(new QStackedWidget(this)),
      text_(new QPlainTextEdit(this)),
      answer_(new MarkdownView(this)),
      note_(new QLabel(this)),
      open_(new QPushButton(tr("Open original"), this)),
      delete_(new QPushButton(tr("Delete"), this)),
      import_(new QPushButton(tr("Import PDFs…"), this)) {
    setWindowTitle(tr("Library"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(980, 640);
    auto* layout = new QVBoxLayout(this);
    auto* filters = new QHBoxLayout;
    search_->setPlaceholderText(tr("Search your library"));
    search_->setClearButtonEnabled(true);
    kind_->addItem(tr("Everything"), QString());
    for (const char* kind : {"webpage", "pdf", "selection", "ai_response", "research"}) {
        kind_->addItem(kindLabel(QLatin1String(kind)), QLatin1String(kind));
    }
    field_->addItem(tr("Anywhere"), QStringLiteral("all"));
    field_->addItem(tr("In titles"), QStringLiteral("title"));
    field_->addItem(tr("In addresses"), QStringLiteral("url"));
    field_->addItem(tr("In the text"), QStringLiteral("content"));
    meaning_->setToolTip(
        tr("Also finds passages with other words. Needs an embedding model, see AI settings."));
    meaning_->setEnabled(!workspace_.settings().ai().embeddingModel.isEmpty());
    filters->addWidget(search_, 1);
    filters->addWidget(field_);
    filters->addWidget(kind_);
    filters->addWidget(meaning_);
    layout->addLayout(filters);

    auto* splitter = new QSplitter(this);
    list_->setItemDelegate(new ResultDelegate(list_));
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->setAccessibleName(tr("Saved items"));
    splitter->addWidget(list_);
    auto* preview = new QWidget(splitter);
    auto* previewLayout = new QVBoxLayout(preview);
    previewLayout->setContentsMargins(10, 0, 0, 0);
    title_->setProperty("role", "heading");
    details_->setProperty("role", "small");
    for (QLabel* label : {title_, details_}) {
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        previewLayout->addWidget(label);
    }
    text_->setReadOnly(true);
    text_->setAccessibleName(tr("Saved text"));
    auto* scroll = new QScrollArea(preview);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* page = new QWidget(scroll);
    auto* pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(0, 6, 8, 6);
    pageLayout->addWidget(answer_);
    pageLayout->addStretch(1);
    scroll->setWidget(page);
    preview_->addWidget(text_);
    preview_->addWidget(scroll);
    previewLayout->addWidget(preview_, 1);
    splitter->addWidget(preview);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    layout->addWidget(splitter, 1);

    note_->setProperty("role", "dim");
    note_->setTextFormat(Qt::PlainText);
    note_->setWordWrap(true);
    auto* row = new QHBoxLayout;
    row->addWidget(import_);
    row->addWidget(note_, 1);
    row->addWidget(delete_);
    row->addWidget(open_);
    layout->addLayout(row);

    auto* delay = new QTimer(this);
    delay->setSingleShot(true);
    delay->setInterval(200);
    connect(delay, &QTimer::timeout, this, &LibraryDialog::load);
    connect(search_, &QLineEdit::textChanged, delay, qOverload<>(&QTimer::start));
    for (QComboBox* box : {kind_, field_})
        connect(box, &QComboBox::currentIndexChanged, this, &LibraryDialog::load);
    connect(meaning_, &QCheckBox::toggled, this, &LibraryDialog::load);
    connect(list_, &QListWidget::currentItemChanged, this, [this](const QListWidgetItem* item) {
        if (item != nullptr) showDocument(item->data(kId).toString());
    });
    connect(answer_, &QTextBrowser::anchorClicked, this, [this](const QUrl& link) {
        const QUrl target = link.scheme() == QLatin1String("cite") ? sources_.value(link.path()) : link;
        if (std::find(sources_.begin(), sources_.end(), target) == sources_.end()) {
            openUnlistedLink(this, target, [this, target] { emit openRequested(target); });
        } else if (url::isWeb(target)) {
            emit openRequested(target);
        }
    });
    connect(import_, &QPushButton::clicked, this, &LibraryDialog::importPdfs);
    connect(delete_, &QPushButton::clicked, this, &LibraryDialog::removeSelected);
    connect(open_, &QPushButton::clicked, this, [this] { emit openRequested(original_); });
    connect(&workspace_.assistant(), &AssistantSession::librarySaved, this, &LibraryDialog::load);
    open_->setEnabled(false);
    delete_->setEnabled(false);
    load();
}

QString LibraryDialog::currentId() const {
    return shownId_;
}

void LibraryDialog::load() {
    const QString query = search_->text().trimmed();
    const QString kind = kind_->currentData().toString();
    const auto show = [this, generation = ++generation_,
                       searching = !query.isEmpty()](const Expected<QJsonDocument>& reply) {
        if (generation != generation_) return;
        const QSignalBlocker blocker(list_);
        list_->clear();
        if (const auto* error = std::get_if<ApiError>(&reply)) {
            note_->setText(error->message);
            return;
        }
        const auto& json = std::get<QJsonDocument>(reply);
        const QJsonArray items =
            searching ? json.object().value(QStringLiteral("hits")).toArray() : json.array();
        for (const QJsonValue& value : items) {
            const QJsonObject entry = value.toObject();
            QStringList about{kindLabel(string(entry, "kind"))};
            if (const int page = entry.value(QStringLiteral("page")).toInt(); page > 0)
                about << tr("page %1").arg(page);
            static const QRegularExpression marks(QStringLiteral("(?:#{1,6}|\\*\\*|\\||-{3,})\\s*"));
            auto* item = new QListWidgetItem(string(entry, "title").simplified(), list_);
            item->setData(kId, string(entry, searching ? "document_id" : "id"));
            item->setData(kAbout, about.join(QStringLiteral(", ")));
            item->setData(kSnippet, string(entry, "snippet").remove(marks).simplified());
            item->setToolTip(item->text().toHtmlEscaped());
            if (item->data(kId).toString() == shownId_) list_->setCurrentItem(item);
        }
        const QJsonArray warnings = json.object().value(QStringLiteral("warnings")).toArray();
        note_->setText(!warnings.isEmpty() ? warnings.first().toString()
                       : !items.isEmpty()  ? QString()
                       : searching         ? tr("Nothing in your library matches.")
                                           : tr("Your library is empty. Save a page or import a PDF."));
        if (list_->currentItem() == nullptr && list_->count() > 0) {
            list_->setCurrentRow(0);
            showDocument(list_->currentItem()->data(kId).toString());
        }
    };
    if (query.isEmpty()) {
        workspace_.api().get(QStringLiteral("documents?limit=500") +
                                 (kind.isEmpty() ? QString() : QStringLiteral("&kind=") + kind),
                             this, show);
        return;
    }
    workspace_.api().post(QStringLiteral("knowledge/search"),
                          {{QStringLiteral("query"), query.left(2000)},
                           {QStringLiteral("field"), field_->currentData().toString()},
                           {QStringLiteral("mode"),
                            meaning_->isChecked() ? QStringLiteral("passage") : QStringLiteral("keyword")},
                           {QStringLiteral("kinds"), kind.isEmpty() ? QJsonArray() : QJsonArray{kind}},
                           {QStringLiteral("limit"), 50},
                           {QStringLiteral("embedding_model"), workspace_.settings().ai().embeddingModel}},
                          this, show);
}

void LibraryDialog::showDocument(const QString& id) {
    shownId_ = id;
    workspace_.api().get(
        QStringLiteral("documents/") + id, this, [this, id](const Expected<QJsonDocument>& reply) {
            if (id != shownId_) return;
            if (const auto* error = std::get_if<ApiError>(&reply)) {
                note_->setText(error->message);
                return;
            }
            const QJsonObject document = std::get<QJsonDocument>(reply).object();
            title_->setText(string(document, "title"));
            QStringList details{kindLabel(string(document, "kind"))};
            if (const int pages = document.value(QStringLiteral("page_count")).toInt(); pages > 0)
                details << counted(pages, "page");
            details << QLocale().toString(
                QDateTime::fromString(string(document, "created_at"), Qt::ISODate).toLocalTime(),
                QLocale::ShortFormat);
            if (!string(document, "url").isEmpty())
                details << url::forDisplay(QUrl(string(document, "url"))).left(200);
            if (document.value(QStringLiteral("ocr_needed")).toBool())
                details << tr("scanned pages without text: OCR needed");
            details_->setText(details.join(QStringLiteral(", ")));
            const QString kind = string(document, "kind");
            const bool markdown = kind == QLatin1String("research") || kind == QLatin1String("ai_response");
            sources_.clear();
            const QJsonArray sources = document.value(QStringLiteral("metadata"))
                                           .toObject()
                                           .value(QStringLiteral("sources"))
                                           .toArray();
            for (const QJsonValue& value : sources) {
                const QJsonObject source = value.toObject();
                sources_.insert(QString::number(source.value(QStringLiteral("id")).toInt()),
                                QUrl(string(source, "url")));
            }
            preview_->setCurrentIndex(markdown ? 1 : 0);
            text_->setPlainText(markdown ? QString() : string(document, "content"));
            answer_->setContent(markdown ? string(document, "content") : QString());
            // The library keeps its own copy of a PDF, which still opens when the original is gone.
            const QString file = string(document, "file_path");
            original_ = file.isEmpty() ? QUrl(string(document, "url")) : QUrl::fromLocalFile(file);
            open_->setEnabled(!original_.isEmpty());
            delete_->setEnabled(true);
        });
}

void LibraryDialog::importPdfs() {
    importing_ += QFileDialog::getOpenFileNames(this, tr("Import PDFs"), {}, tr("PDF documents (*.pdf)"));
    importNext();
}

void LibraryDialog::importNext() {
    import_->setEnabled(importing_.isEmpty());
    if (importing_.isEmpty()) return;
    const QString path = importing_.takeFirst();
    note_->setText(tr("Importing %1").arg(QFileInfo(path).fileName()));
    workspace_.assistant().importPdf(path, QUrl::fromLocalFile(path),
                                     [self = QPointer(this)](const QString& message, bool) {
                                         if (!self) return;
                                         self->importNext();
                                         self->note_->setText(message);
                                     });
}

void LibraryDialog::removeSelected() {
    const QString id = currentId();
    if (id.isEmpty() || QMessageBox::question(this, tr("Delete"),
                                              tr("Delete \"%1\" from the library?").arg(title_->text())) !=
                            QMessageBox::Yes) {
        return;
    }
    workspace_.api().remove(QStringLiteral("documents/") + id, this,
                            [this](const Expected<QJsonDocument>& reply) {
                                if (const auto* error = std::get_if<ApiError>(&reply)) {
                                    note_->setText(error->message);
                                    return;
                                }
                                shownId_.clear();
                                title_->clear();
                                details_->clear();
                                text_->clear();
                                answer_->setContent({});
                                open_->setEnabled(false);
                                delete_->setEnabled(false);
                                load();
                            });
}

}  // namespace aura
