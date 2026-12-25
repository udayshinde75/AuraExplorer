#pragma once

#include "aura/storage/Database.h"

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>
#include <QUrl>

#include <optional>

namespace aura {

struct HistoryEntry {
    QUrl url;
    QString title;
    int visitCount = 0;
    QDateTime lastVisit;
};

class HistoryStore : public QObject {
    Q_OBJECT
public:
    explicit HistoryStore(Database& db, QObject* parent = nullptr) : QObject(parent), db_(db) {}

    void addVisit(const QUrl& url, const QString& title);
    void setTitle(const QUrl& url, const QString& title);
    /// Every word must occur in the title or address. Empty text lists everything, newest first.
    QList<HistoryEntry> search(const QString& text, int limit = 200) const;
    void remove(const QUrl& url);
    void clear();

signals:
    void changed();

private:
    Database& db_;
};

struct Bookmark {
    QUrl url;
    QString title;
    QDateTime createdAt;
};

class BookmarkStore : public QObject {
    Q_OBJECT
public:
    explicit BookmarkStore(Database& db, QObject* parent = nullptr) : QObject(parent), db_(db) {}

    void add(const QUrl& url, const QString& title);
    void remove(const QUrl& url);
    bool contains(const QUrl& url) const;
    QList<Bookmark> search(const QString& text = {}, int limit = 1000) const;

signals:
    void changed();

private:
    Database& db_;
};

struct SessionTab {
    QUrl url;
    QString title;
    bool active = false;
};

class SessionStore {
public:
    explicit SessionStore(Database& db) : db_(db) {}
    void save(const QList<SessionTab>& tabs);
    QList<SessionTab> load() const;

private:
    Database& db_;
};

struct DownloadRecord {
    qint64 id = 0;
    QUrl url;
    QString path;
    QString state;  // in_progress, completed, cancelled, interrupted
    qint64 bytes = 0;
    QDateTime startedAt;
};

class DownloadStore {
public:
    explicit DownloadStore(Database& db) : db_(db) {}
    qint64 add(const QUrl& url, const QString& path);
    void update(qint64 id, const QString& state, qint64 bytes);
    QList<DownloadRecord> recent(int limit = 200) const;
    void clearFinished();
    /// Downloads cannot survive a restart. Anything still open from the last run was interrupted.
    void markStaleAsInterrupted();

private:
    Database& db_;
};

class KeyValueStore {
public:
    explicit KeyValueStore(Database& db) : db_(db) {}
    std::optional<QString> get(const QString& key) const;
    void set(const QString& key, const QString& value);

private:
    Database& db_;
};

}  // namespace aura
