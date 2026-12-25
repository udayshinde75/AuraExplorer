#include "aura/storage/Database.h"

#include "aura/common/Log.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSqlError>
#include <QUuid>

namespace aura {

Database::Database(const QString& path, const QString& migrationsDir)
    : connection_(QStringLiteral("aura-") + QUuid::createUuid().toString(QUuid::WithoutBraces)) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    try {
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection_);
            db.setDatabaseName(path);
            db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=5000"));
            if (!db.open())
                throw DatabaseError(QStringLiteral("Cannot open %1: %2").arg(path, db.lastError().text()));
        }
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
        exec(QStringLiteral("PRAGMA journal_mode = WAL"));
        exec(QStringLiteral("PRAGMA synchronous = NORMAL"));
        exec(QStringLiteral("PRAGMA foreign_keys = ON"));
        migrate(migrationsDir);
    } catch (...) {
        QSqlDatabase::removeDatabase(connection_);
        throw;
    }
}

Database::~Database() {
    handle().close();
    QSqlDatabase::removeDatabase(connection_);
}

QSqlDatabase Database::handle() const {
    return QSqlDatabase::database(connection_, false);
}

QSqlQuery Database::exec(const QString& sql, std::initializer_list<QVariant> values) {
    QSqlQuery query(handle());
    query.setForwardOnly(true);
    if (!query.prepare(sql)) throw DatabaseError(query.lastError().text());
    for (const QVariant& value : values) query.addBindValue(value);
    if (!query.exec()) throw DatabaseError(query.lastError().text());
    return query;
}

int Database::version() {
    QSqlQuery query = exec(QStringLiteral("PRAGMA user_version"));
    return query.next() ? query.value(0).toInt() : 0;
}

void Database::migrate(const QString& directory) {
    const QStringList files =
        QDir(directory).entryList({QStringLiteral("????_*.sql")}, QDir::Files, QDir::Name);
    if (files.isEmpty()) throw DatabaseError(QStringLiteral("No migrations found in %1").arg(directory));
    const int current = version();
    const int latest = files.last().left(4).toInt();
    if (current > latest) {
        throw DatabaseError(QStringLiteral("The database is from a newer version of AURA (%1 > %2).")
                                .arg(current)
                                .arg(latest));
    }
    for (const QString& name : files) {
        const int number = name.left(4).toInt();
        if (number <= current) continue;
        QFile file(QDir(directory).filePath(name));
        if (!file.open(QIODevice::ReadOnly)) throw DatabaseError(QStringLiteral("Cannot read %1").arg(name));
        QString sql = QString::fromUtf8(file.readAll());
        static const QRegularExpression comments(QStringLiteral("--[^\\n]*"));
        sql.remove(comments);
        Transaction transaction(*this);
        // QSqlQuery runs one statement at a time. Browser migrations contain no triggers or ';' in literals.
        const QStringList statements = sql.split(QLatin1Char(';'), Qt::SkipEmptyParts);
        for (const QString& statement : statements) {
            if (!statement.trimmed().isEmpty()) exec(statement);
        }
        exec(QStringLiteral("PRAGMA user_version = %1").arg(number));
        transaction.commit();
        qCInfo(lcStorage) << "applied migration" << name;
    }
}

Database::Transaction::Transaction(Database& db) : db_(db) {
    db_.exec(QStringLiteral("BEGIN IMMEDIATE"));
}

Database::Transaction::~Transaction() {
    if (!open_) return;
    QSqlQuery query(db_.handle());
    if (!query.exec(QStringLiteral("ROLLBACK")))
        qCWarning(lcStorage) << "rollback failed" << query.lastError().text();
}

void Database::Transaction::commit() {
    db_.exec(QStringLiteral("COMMIT"));
    open_ = false;
}

}  // namespace aura
