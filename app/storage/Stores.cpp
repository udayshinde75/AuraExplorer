#include "aura/storage/Stores.h"

namespace aura {

namespace {

QString stored(const QUrl& url) {
    return QString::fromUtf8(url.adjusted(QUrl::RemovePassword).toEncoded());
}

QUrl loaded(const QVariant& value) {
    return QUrl::fromEncoded(value.toString().toUtf8());
}

qint64 now() {
    return QDateTime::currentMSecsSinceEpoch();
}

/// " WHERE" clause that requires every word of `text` in title or url, with the matching values.
QPair<QString, QVariantList> filter(const QString& text) {
    QStringList conditions;
    QVariantList values;
    const QStringList words = text.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (QString word : words) {
        word.replace(QLatin1Char('\\'), QLatin1String("\\\\"));
        word.replace(QLatin1Char('%'), QLatin1String("\\%"));
        word.replace(QLatin1Char('_'), QLatin1String("\\_"));
        conditions << QStringLiteral("(title LIKE ? ESCAPE '\\' OR url LIKE ? ESCAPE '\\')");
        const QString pattern = QLatin1Char('%') + word + QLatin1Char('%');
        values << pattern << pattern;
    }
    if (conditions.isEmpty()) return {QString(), values};
    return {QStringLiteral(" WHERE ") + conditions.join(QStringLiteral(" AND ")), values};
}

QSqlQuery select(Database& db, const QString& columns, const QString& order, const QString& text, int limit) {
    auto [where, values] = filter(text);
    values << limit;
    QSqlQuery query = db.exec(QStringLiteral("SELECT 1"));
    if (!query.prepare(columns + where + order + QStringLiteral(" LIMIT ?"))) throw DatabaseError(columns);
    for (const QVariant& value : std::as_const(values)) query.addBindValue(value);
    if (!query.exec()) throw DatabaseError(columns);
    return query;
}

}  // namespace

void HistoryStore::addVisit(const QUrl& url, const QString& title) {
    db_.exec(QStringLiteral("INSERT INTO history (url, title, last_visit) VALUES (?, ?, ?)"
                            " ON CONFLICT(url) DO UPDATE SET visit_count = visit_count + 1,"
                            " last_visit = excluded.last_visit,"
                            " title = CASE WHEN excluded.title = '' THEN title ELSE excluded.title END"),
             {stored(url), title.isNull() ? QStringLiteral("") : title, now()});
    emit changed();
}

void HistoryStore::setTitle(const QUrl& url, const QString& title) {
    db_.exec(QStringLiteral("UPDATE history SET title = ? WHERE url = ?"), {title, stored(url)});
    emit changed();
}

QList<HistoryEntry> HistoryStore::search(const QString& text, int limit) const {
    QSqlQuery query = select(db_, QStringLiteral("SELECT url, title, visit_count, last_visit FROM history"),
                             QStringLiteral(" ORDER BY last_visit DESC"), text, limit);
    QList<HistoryEntry> result;
    while (query.next()) {
        result.append({loaded(query.value(0)), query.value(1).toString(), query.value(2).toInt(),
                       QDateTime::fromMSecsSinceEpoch(query.value(3).toLongLong())});
    }
    return result;
}

void HistoryStore::remove(const QUrl& url) {
    db_.exec(QStringLiteral("DELETE FROM history WHERE url = ?"), {stored(url)});
    emit changed();
}

void HistoryStore::clear() {
    db_.exec(QStringLiteral("DELETE FROM history"));
    emit changed();
}

void BookmarkStore::add(const QUrl& url, const QString& title) {
    db_.exec(QStringLiteral("INSERT INTO bookmarks (url, title, created_at) VALUES (?, ?, ?)"
                            " ON CONFLICT(url) DO UPDATE SET title = excluded.title"),
             {stored(url), title.isEmpty() ? url.host() : title, now()});
    emit changed();
}

void BookmarkStore::remove(const QUrl& url) {
    db_.exec(QStringLiteral("DELETE FROM bookmarks WHERE url = ?"), {stored(url)});
    emit changed();
}

bool BookmarkStore::contains(const QUrl& url) const {
    return db_.exec(QStringLiteral("SELECT 1 FROM bookmarks WHERE url = ?"), {stored(url)}).next();
}

QList<Bookmark> BookmarkStore::search(const QString& text, int limit) const {
    QSqlQuery query = select(db_, QStringLiteral("SELECT url, title, created_at FROM bookmarks"),
                             QStringLiteral(" ORDER BY created_at DESC, id DESC"), text, limit);
    QList<Bookmark> result;
    while (query.next()) {
        result.append({loaded(query.value(0)), query.value(1).toString(),
                       QDateTime::fromMSecsSinceEpoch(query.value(2).toLongLong())});
    }
    return result;
}

void SessionStore::save(const QList<SessionTab>& tabs) {
    Database::Transaction transaction(db_);
    db_.exec(QStringLiteral("DELETE FROM session_tabs"));
    int position = 0;
    for (const SessionTab& tab : tabs) {
        db_.exec(
            QStringLiteral("INSERT INTO session_tabs (position, url, title, active) VALUES (?, ?, ?, ?)"),
            {position++, stored(tab.url), tab.title.isNull() ? QStringLiteral("") : tab.title,
             int(tab.active)});
    }
    transaction.commit();
}

QList<SessionTab> SessionStore::load() const {
    QSqlQuery query =
        db_.exec(QStringLiteral("SELECT url, title, active FROM session_tabs ORDER BY position"));
    QList<SessionTab> result;
    while (query.next()) {
        result.append({loaded(query.value(0)), query.value(1).toString(), query.value(2).toBool()});
    }
    return result;
}

qint64 DownloadStore::add(const QUrl& url, const QString& path) {
    return db_
        .exec(QStringLiteral(
                  "INSERT INTO downloads (url, path, state, started_at) VALUES (?, ?, 'in_progress', ?)"),
              {stored(url), path, now()})
        .lastInsertId()
        .toLongLong();
}

void DownloadStore::update(qint64 id, const QString& state, qint64 bytes) {
    db_.exec(QStringLiteral("UPDATE downloads SET state = ?, bytes = ? WHERE id = ?"), {state, bytes, id});
}

QList<DownloadRecord> DownloadStore::recent(int limit) const {
    QSqlQuery query = db_.exec(
        QStringLiteral(
            "SELECT id, url, path, state, bytes, started_at FROM downloads ORDER BY id DESC LIMIT ?"),
        {limit});
    QList<DownloadRecord> result;
    while (query.next()) {
        result.append({query.value(0).toLongLong(), loaded(query.value(1)), query.value(2).toString(),
                       query.value(3).toString(), query.value(4).toLongLong(),
                       QDateTime::fromMSecsSinceEpoch(query.value(5).toLongLong())});
    }
    return result;
}

void DownloadStore::clearFinished() {
    db_.exec(QStringLiteral("DELETE FROM downloads WHERE state != 'in_progress'"));
}

void DownloadStore::markStaleAsInterrupted() {
    db_.exec(QStringLiteral("UPDATE downloads SET state = 'interrupted' WHERE state = 'in_progress'"));
}

std::optional<QString> KeyValueStore::get(const QString& key) const {
    QSqlQuery query = db_.exec(QStringLiteral("SELECT value FROM settings WHERE key = ?"), {key});
    if (!query.next()) return std::nullopt;
    return query.value(0).toString();
}

void KeyValueStore::set(const QString& key, const QString& value) {
    db_.exec(QStringLiteral("INSERT INTO settings (key, value) VALUES (?, ?)"
                            " ON CONFLICT(key) DO UPDATE SET value = excluded.value"),
             {key, value.isNull() ? QStringLiteral("") : value});
}

}  // namespace aura
