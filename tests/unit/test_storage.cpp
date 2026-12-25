#include "aura/settings/SettingsManager.h"
#include "aura/storage/Database.h"
#include "aura/storage/Stores.h"

#include <QFile>
#include <QSignalSpy>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTemporaryDir>
#include <QThread>

#include <gtest/gtest.h>

using namespace aura;

namespace {

class Storage : public testing::Test {
protected:
    QString path() const { return dir_.filePath(QStringLiteral("browser.db")); }
    QTemporaryDir dir_;
};

QUrl page(int n) {
    return QUrl(QStringLiteral("https://example.com/%1").arg(n));
}

TEST_F(Storage, MigrationsRunOnceAndDataSurvivesReopening) {
    int version = 0;
    {
        Database db(path());
        version = db.version();
        EXPECT_GE(version, 2);
        BookmarkStore(db).add(page(1), QStringLiteral("One"));
        EXPECT_EQ(db.exec(QStringLiteral("PRAGMA journal_mode")).record().count(), 1);
    }
    Database db(path());
    EXPECT_EQ(db.version(), version);
    EXPECT_TRUE(BookmarkStore(db).contains(page(1)));
}

TEST_F(Storage, UsesWriteAheadLog) {
    Database db(path());
    QSqlQuery query = db.exec(QStringLiteral("PRAGMA journal_mode"));
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toString(), QStringLiteral("wal"));
}

TEST_F(Storage, ADatabaseFromANewerVersionIsNotTouched) {
    { Database(path()).exec(QStringLiteral("PRAGMA user_version = 999")); }
    EXPECT_THROW(Database{path()}, DatabaseError);
}

TEST_F(Storage, ADamagedFileIsReportedNotOverwritten) {
    QFile file(path());
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write(QByteArray(8192, 'x'));
    file.close();
    EXPECT_THROW(Database{path()}, DatabaseError);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_EQ(file.readAll(), QByteArray(8192, 'x'));
}

TEST_F(Storage, UncommittedWorkIsRolledBack) {
    Database db(path());
    {
        const Database::Transaction transaction(db);
        KeyValueStore(db).set(QStringLiteral("a"), QStringLiteral("1"));
    }
    EXPECT_FALSE(KeyValueStore(db).get(QStringLiteral("a")).has_value());
    {
        Database::Transaction transaction(db);
        KeyValueStore(db).set(QStringLiteral("a"), QStringLiteral("1"));
        transaction.commit();
    }
    EXPECT_EQ(KeyValueStore(db).get(QStringLiteral("a")), QStringLiteral("1"));
}

TEST_F(Storage, TwoConnectionsCanWriteAtTheSameTime) {
    Database db(path());
    const std::unique_ptr<QThread> other(QThread::create([this] {
        Database second(path());
        HistoryStore history(second);
        for (int i = 0; i < 100; ++i) history.addVisit(page(1000 + i), QStringLiteral("other"));
    }));
    other->start();
    HistoryStore history(db);
    for (int i = 0; i < 100; ++i) history.addVisit(page(i), QStringLiteral("mine"));
    ASSERT_TRUE(other->wait(20000));
    EXPECT_EQ(history.search({}, 1000).size(), 200);
}

TEST_F(Storage, HistoryCountsVisitsAndFindsEveryWord) {
    Database db(path());
    HistoryStore history(db);
    history.addVisit(page(1), QStringLiteral("Smart pointers in C++"));
    history.addVisit(page(1), QStringLiteral("Smart pointers in C++"));
    history.addVisit(page(2), QStringLiteral("Cooking pasta"));
    const auto found = history.search(QStringLiteral("pointers smart"));
    ASSERT_EQ(found.size(), 1);
    EXPECT_EQ(found[0].visitCount, 2);
    EXPECT_EQ(history.search(QStringLiteral("example.com")).size(), 2);
    EXPECT_TRUE(history.search(QStringLiteral("smart pasta")).isEmpty());
}

TEST_F(Storage, SearchTextIsDataNotSql) {
    Database db(path());
    HistoryStore history(db);
    history.addVisit(page(1), QStringLiteral("100% wool_hat"));
    history.addVisit(page(2), QStringLiteral("plain"));
    EXPECT_EQ(history.search(QStringLiteral("%")).size(), 1);
    EXPECT_EQ(history.search(QStringLiteral("_")).size(), 1);
    EXPECT_TRUE(history.search(QStringLiteral("' OR 1=1 --")).isEmpty());
    history.addVisit(page(3), QStringLiteral("x'); DROP TABLE history; --"));
    EXPECT_EQ(history.search({}).size(), 3);
}

TEST_F(Storage, HistoryCanBeDeleted) {
    Database db(path());
    HistoryStore history(db);
    history.addVisit(page(1), {});
    history.addVisit(page(2), {});
    QSignalSpy changed(&history, &HistoryStore::changed);
    history.remove(page(1));
    EXPECT_EQ(history.search({}).size(), 1);
    history.clear();
    EXPECT_TRUE(history.search({}).isEmpty());
    EXPECT_EQ(changed.count(), 2);
}

TEST_F(Storage, SessionIsReplacedAsAWholeAndKeepsItsOrder) {
    Database db(path());
    SessionStore session(db);
    session.save({{page(1), QStringLiteral("a"), false}, {page(2), QStringLiteral("b"), true}});
    session.save({{page(3), QStringLiteral("c"), false}, {page(2), QStringLiteral("b"), true}});
    const auto tabs = session.load();
    ASSERT_EQ(tabs.size(), 2);
    EXPECT_EQ(tabs[0].url, page(3));
    EXPECT_TRUE(tabs[1].active);
}

TEST_F(Storage, DownloadsLeftOpenByACrashAreMarked) {
    Database db(path());
    DownloadStore downloads(db);
    const qint64 open = downloads.add(page(1), QStringLiteral("/tmp/a"));
    const qint64 done = downloads.add(page(2), QStringLiteral("/tmp/b"));
    downloads.update(done, QStringLiteral("completed"), 10);
    downloads.markStaleAsInterrupted();
    for (const DownloadRecord& record : downloads.recent()) {
        EXPECT_EQ(record.state,
                  record.id == open ? QStringLiteral("interrupted") : QStringLiteral("completed"));
    }
    downloads.clearFinished();
    EXPECT_TRUE(downloads.recent().isEmpty());
}

TEST_F(Storage, SettingsSurviveARestart) {
    {
        Database db(path());
        KeyValueStore store(db);
        SettingsManager settings(store);
        AiSettings ai = settings.ai();
        EXPECT_EQ(ai.mode, AiMode::Local);
        ai.mode = AiMode::Hybrid;
        ai.localModel = QStringLiteral("qwen");
        ai.temperature = 0.7;
        ai.routing.insert(QStringLiteral("chat"), QStringLiteral("openai"));
        settings.setAi(ai);
        BrowserSettings browser = settings.browser();
        browser.agentPrivateHosts = {QStringLiteral("localhost:3000")};
        EXPECT_TRUE(browser.warnDangerousSites);
        browser.warnDangerousSites = false;
        settings.setBrowser(browser);
    }
    Database db(path());
    KeyValueStore store(db);
    const SettingsManager settings(store);
    EXPECT_EQ(settings.ai().mode, AiMode::Hybrid);
    EXPECT_EQ(settings.ai().localModel, QStringLiteral("qwen"));
    EXPECT_DOUBLE_EQ(settings.ai().temperature, 0.7);
    EXPECT_EQ(settings.ai().providerFor(QStringLiteral("chat")), QStringLiteral("openai"));
    EXPECT_EQ(settings.browser().agentPrivateHosts, QStringList{QStringLiteral("localhost:3000")});
    EXPECT_FALSE(settings.browser().warnDangerousSites);
}

TEST_F(Storage, DamagedSettingsFallBackToSafeDefaults) {
    Database db(path());
    KeyValueStore store(db);
    store.set(QStringLiteral("ai"),
              QStringLiteral(
                  R"({"mode":"evil","temperature":99,"timeout_seconds":-5,"allow_private_to_cloud":"yes"})"));
    store.set(QStringLiteral("browser"), QStringLiteral("not json"));
    const SettingsManager settings(store);
    EXPECT_EQ(settings.ai().mode, AiMode::Local);
    EXPECT_LE(settings.ai().temperature, 2.0);
    EXPECT_GE(settings.ai().timeoutSeconds, 1);
    EXPECT_FALSE(settings.ai().allowPrivateToCloud);
    EXPECT_TRUE(settings.browser().searchTemplate.contains(QStringLiteral("%1")));
    EXPECT_TRUE(settings.browser().warnDangerousSites);
}

}  // namespace
