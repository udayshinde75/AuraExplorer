#include "aura/ui/AddressBar.h"

#include "aura/common/UrlUtils.h"
#include "aura/ui/Theme.h"

#include <QAbstractItemView>
#include <QAction>
#include <QCompleter>
#include <QKeyEvent>
#include <QSet>

namespace aura {

AddressBar::AddressBar(BrowserContext& context, QWidget* parent)
    : QLineEdit(parent),
      context_(context),
      security_(addAction(theme::icon(QStringLiteral("search")), QLineEdit::LeadingPosition)),
      star_(addAction(theme::icon(QStringLiteral("star")), QLineEdit::TrailingPosition)) {
    setObjectName(QStringLiteral("addressBar"));
    setPlaceholderText(tr("Search or enter an address"));
    setAccessibleName(tr("Address and search"));
    auto* completer = new QCompleter(&suggestions_, this);
    completer->setCompletionMode(QCompleter::UnfilteredPopupCompletion);
    completer->setCompletionRole(Qt::UserRole);
    completer->setMaxVisibleItems(8);
    setCompleter(completer);
    connect(this, &QLineEdit::textEdited, this, [this](const QString& text) {
        edited_ = true;
        suggest(text);
        updateMarks();
    });
    connect(this, &QLineEdit::returnPressed, this, [this] {
        if (text().trimmed().isEmpty()) return;
        edited_ = false;
        emit submitted(text());
    });
    connect(completer, qOverload<const QModelIndex&>(&QCompleter::activated), this,
            [this](const QModelIndex& index) {
                edited_ = false;
                emit submitted(index.data(Qt::UserRole).toString());
            });
    connect(star_, &QAction::triggered, this, &AddressBar::bookmarkToggled);
    connect(&context_.stores().bookmarks, &BookmarkStore::changed, this, &AddressBar::updateMarks);
    updateMarks();
}

void AddressBar::showUrl(const QUrl& url) {
    if (url == url_ && !text().isEmpty()) return;
    url_ = url;
    if (!edited_) {
        setText(url::forDisplay(url));
        setCursorPosition(0);
    }
    updateMarks();
}

void AddressBar::reset(const QUrl& url) {
    edited_ = false;
    url_ = url;
    setText(url::forDisplay(url));
    setCursorPosition(0);
    updateMarks();
}

void AddressBar::updateMarks() {
    const bool shown = !edited_ && !url::isInternal(url_) && !url_.isEmpty();
    const bool blocked = !edited_ && !url::blockedAddress(url_).isEmpty();
    const bool secure = url_.scheme() == QLatin1String("https");
    const bool insecure = url_.scheme() == QLatin1String("http") && !url::isPrivateHost(url_.host());
    security_->setIcon(theme::icon(blocked    ? QStringLiteral("warning")
                                   : !shown   ? QStringLiteral("search")
                                   : secure   ? QStringLiteral("lock")
                                   : insecure ? QStringLiteral("warning")
                                              : QStringLiteral("page")));
    security_->setToolTip(blocked    ? tr("AURA did not open this site: it may be dangerous")
                          : !shown   ? QString()
                          : secure   ? tr("The connection is encrypted")
                          : insecure ? tr("The connection is not encrypted")
                                     : tr("From this computer or network"));
    const bool marked = shown && context_.stores().bookmarks.contains(url_);
    star_->setVisible(shown);
    star_->setIcon(theme::icon(marked ? QStringLiteral("star-filled") : QStringLiteral("star")));
    star_->setToolTip(marked ? tr("Remove bookmark") : tr("Bookmark this page"));
}

void AddressBar::suggest(const QString& text) {
    suggestions_.clear();
    if (text.trimmed().size() < 2) return;
    QSet<QUrl> seen;
    const auto add = [this, &seen](const QUrl& url, const QString& title, const QString& icon) {
        if (suggestions_.rowCount() >= 8 || seen.contains(url)) return;
        seen.insert(url);
        const QString shown = url::forDisplay(url);
        auto* item = new QStandardItem(theme::icon(icon),
                                       title.isEmpty() ? shown : title + QStringLiteral("  ·  ") + shown);
        item->setData(QString::fromUtf8(url.toEncoded()), Qt::UserRole);
        suggestions_.appendRow(item);
    };
    for (const Bookmark& bookmark : context_.stores().bookmarks.search(text, 4)) {
        add(bookmark.url, bookmark.title, QStringLiteral("star"));
    }
    for (const HistoryEntry& entry : context_.stores().history.search(text, 8)) {
        add(entry.url, entry.title, QStringLiteral("history"));
    }
}

void AddressBar::focusInEvent(QFocusEvent* event) {
    QLineEdit::focusInEvent(event);
    if (event->reason() == Qt::MouseFocusReason) {
        selectOnRelease_ = true;
    } else if (event->reason() != Qt::PopupFocusReason) {
        selectAll();
    }
}

void AddressBar::mouseReleaseEvent(QMouseEvent* event) {
    QLineEdit::mouseReleaseEvent(event);
    if (selectOnRelease_ && !hasSelectedText()) selectAll();
    selectOnRelease_ = false;
}

void AddressBar::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        reset(url_);
        emit dismissed();
        return;
    }
    QLineEdit::keyPressEvent(event);
}

}  // namespace aura
