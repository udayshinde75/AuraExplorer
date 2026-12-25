#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QUrl>

#include <optional>
#include <vector>

namespace aura {

/// Knows the addresses of phishing and malware sites.
///
/// The complete lists are downloaded and compared here, so no address the user visits is sent to anyone.
/// A list that cannot be fetched or makes no sense never replaces the last good one.
class SiteGuard : public QObject {
    Q_OBJECT
public:
    enum class Threat { Phishing, Malware };

    /// Always listed, so that the warning can be seen without visiting a dangerous site. The name cannot
    /// exist.
    static constexpr const char* kTestHost = "dangerous.invalid";

    explicit SiteGuard(QString directory, QObject* parent = nullptr);

    /// The folder the lists come from. Empty: nothing is ever downloaded.
    static QUrl defaultSource();
    void setSource(const QUrl& folder) { source_ = folder; }
    /// While off, nothing is listed and nothing is downloaded.
    void setEnabled(bool enabled);
    bool isEnabled() const { return enabled_; }
    /// Reads the stored lists and keeps them current from now on.
    void start();

    /// What the lists say, whatever the user allowed. The agent is held to this.
    std::optional<Threat> listed(const QUrl& url) const;
    /// As listed(), except for sites the user chose to open.
    std::optional<Threat> check(const QUrl& url) const;
    /// Until AURA ends.
    void allow(const QUrl& url);

    int size() const;
    /// When the older of the two lists was fetched; invalid if one is missing.
    QDateTime updated() const;

signals:
    void changed();

private:
    struct List {
        Threat threat;
        QString fileName;
        int atLeast;  // fewer addresses mean that this is not the list
        QSet<QByteArray> hosts;
        QDateTime fetched;
        bool loading = false;
    };

    static QSet<QByteArray> parse(const QByteArray& text);
    QString path(const List& list) const;
    void load(List& list);
    void refresh();
    void fetch(List& list);
    /// The entry that covers this address: its host or a parent domain. Empty if there is none.
    QByteArray match(const QUrl& url, Threat* threat = nullptr) const;

    QString directory_;
    QUrl source_;
    bool enabled_ = true;
    bool started_ = false;
    std::vector<List> lists_;  // never resized: downloads refer to its elements
    QSet<QByteArray> allowed_;
    QNetworkAccessManager network_;
    QTimer timer_;
};

}  // namespace aura
