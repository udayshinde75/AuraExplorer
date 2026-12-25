#pragma once

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QString>
#include <QVariant>

#include <initializer_list>
#include <stdexcept>

namespace aura {

class DatabaseError : public std::runtime_error {
public:
    explicit DatabaseError(const QString& message) : std::runtime_error(message.toStdString()) {}
};

/// The browser's own SQLite database: history, bookmarks, session, downloads, settings.
/// One object per thread. Constructing it opens the file and applies pending migrations.
class Database {
public:
    explicit Database(const QString& path,
                      const QString& migrationsDir = QStringLiteral(":/migrations/browser"));
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    /// Prepares, binds and executes. Throws DatabaseError on failure.
    QSqlQuery exec(const QString& sql, std::initializer_list<QVariant> values = {});
    int version();

    /// Rolls back on destruction unless commit() was called.
    class Transaction {
    public:
        explicit Transaction(Database& db);
        ~Transaction();
        Transaction(const Transaction&) = delete;
        Transaction& operator=(const Transaction&) = delete;
        void commit();

    private:
        Database& db_;
        bool open_ = true;
    };

private:
    void migrate(const QString& directory);
    QSqlDatabase handle() const;

    QString connection_;
};

}  // namespace aura
