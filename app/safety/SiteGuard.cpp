#include "aura/safety/SiteGuard.h"

#include "aura/common/Log.h"
#include "aura/common/UrlUtils.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkReply>
#include <QSaveFile>

#include <algorithm>
#include <chrono>
#include <utility>

namespace aura {

using namespace std::chrono_literals;

namespace {

constexpr qint64 kMaxBytes = 8 * 1024 * 1024;
constexpr qint64 kMaxAgeSeconds = 12 * 60 * 60;  // the publisher renews the lists twice a day
constexpr auto kLookAgain = 1h;                  // also the pause after a failed download
constexpr int kTimeoutMs = 30'000;

bool isHostName(const QByteArray& name) {
    if (name.size() < 4 || name.size() > 253 || !name.contains('.') || name.startsWith('.')) return false;
    bool letters = false;
    for (const char c : name) {
        const bool letter = c >= 'a' && c <= 'z';
        letters = letters || letter;
        if (!letter && !(c >= '0' && c <= '9') && c != '.' && c != '-' && c != '_') return false;
    }
    return letters;  // not an address such as 0.0.0.0, which hosts files list for themselves
}

QByteArray hostOf(const QUrl& url) {
    QByteArray host = url.host(QUrl::FullyEncoded).toLatin1().toLower();
    while (host.endsWith('.')) host.chop(1);
    return host;
}

}  // namespace

SiteGuard::SiteGuard(QString directory, QObject* parent)
    : QObject(parent), directory_(std::move(directory)), source_(defaultSource()) {
    lists_ = {{Threat::Phishing, QStringLiteral("phishing-filter-hosts.txt"), 500, {}, {}},
              {Threat::Malware, QStringLiteral("urlhaus-filter-hosts-online.txt"), 20, {}, {}}};
    network_.setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);
    timer_.setInterval(kLookAgain);
    connect(&timer_, &QTimer::timeout, this, &SiteGuard::refresh);
}

QUrl SiteGuard::defaultSource() {
    return QUrl(QStringLiteral("https://malware-filter.gitlab.io/malware-filter/"));
}

void SiteGuard::setEnabled(bool enabled) {
    if (enabled_ == enabled) return;
    enabled_ = enabled;
    if (enabled_ && started_) refresh();
    emit changed();
}

void SiteGuard::start() {
    started_ = true;
    for (List& list : lists_) load(list);
    emit changed();
    refresh();
    timer_.start();
}

QSet<QByteArray> SiteGuard::parse(const QByteArray& text) {
    QSet<QByteArray> hosts;
    for (QByteArray line : text.split('\n')) {
        if (const qsizetype comment = line.indexOf('#'); comment >= 0) line.truncate(comment);
        line = line.simplified().toLower();
        if (line.isEmpty()) continue;
        const QList<QByteArray> words = line.split(' ');
        if (words.size() != 2 || (words[0] != "0.0.0.0" && words[0] != "127.0.0.1")) continue;
        QByteArray host = words[1];
        while (host.endsWith('.')) host.chop(1);
        if (isHostName(host)) hosts.insert(host);
    }
    return hosts;
}

QString SiteGuard::path(const List& list) const {
    return QDir(directory_).filePath(list.fileName);
}

void SiteGuard::load(List& list) {
    QFile file(path(list));
    if (file.size() > kMaxBytes || !file.open(QIODevice::ReadOnly)) return;
    QSet<QByteArray> hosts = parse(file.readAll());
    if (hosts.size() < list.atLeast) return;
    list.hosts = std::move(hosts);
    list.fetched = QFileInfo(file).lastModified();
}

void SiteGuard::refresh() {
    if (!enabled_ || source_.isEmpty()) return;
    const QDateTime now = QDateTime::currentDateTime();
    for (List& list : lists_) {
        const qint64 age = list.fetched.isValid() ? list.fetched.secsTo(now) : -1;
        // A time in the future comes from a changed clock and says nothing.
        if (!list.loading && (age < 0 || age >= kMaxAgeSeconds)) fetch(list);
    }
}

void SiteGuard::fetch(List& list) {
    const QUrl url = source_.resolved(QUrl(list.fileName));
    if (url.scheme() != QLatin1String("https") && !url::isPrivateHost(url.host())) {
        qCWarning(lcSafety) << "site lists are only fetched over https";
        return;
    }
    list.loading = true;
    QNetworkRequest request(url);
    request.setTransferTimeout(kTimeoutMs);
    request.setHeader(QNetworkRequest::UserAgentHeader, QByteArrayLiteral("AURA/" AURA_VERSION));
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    QNetworkReply* reply = network_.get(request);
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64) {
        if (received > kMaxBytes) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, &list] {
        reply->deleteLater();
        list.loading = false;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() != QNetworkReply::NoError || status != 200) {
            qCWarning(lcSafety) << "could not fetch" << list.fileName << status << reply->errorString();
            return;
        }
        const QByteArray text = reply->readAll();
        QSet<QByteArray> hosts = parse(text);
        if (hosts.size() < list.atLeast) {
            qCWarning(lcSafety) << "ignored" << list.fileName << "with only" << hosts.size() << "addresses";
            return;
        }
        QDir().mkpath(directory_);
        QSaveFile file(path(list));
        if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size() || !file.commit())
            qCWarning(lcSafety) << "could not store" << list.fileName << file.errorString();
        list.hosts = std::move(hosts);
        list.fetched = QDateTime::currentDateTime();
        qCInfo(lcSafety) << "fetched" << list.fileName << "with" << list.hosts.size() << "addresses";
        emit changed();
    });
}

QByteArray SiteGuard::match(const QUrl& url, Threat* threat) const {
    if (!enabled_ || !url::isWeb(url)) return {};
    // An entry covers its subdomains too. A single last label, such as "com", is never an entry.
    for (QByteArray name = hostOf(url); name.contains('.'); name.remove(0, name.indexOf('.') + 1)) {
        if (name == kTestHost) {
            if (threat != nullptr) *threat = Threat::Phishing;
            return name;
        }
        // From the last list to the first: malware is the more serious finding.
        for (auto list = lists_.crbegin(); list != lists_.crend(); ++list) {
            if (!list->hosts.contains(name)) continue;
            if (threat != nullptr) *threat = list->threat;
            return name;
        }
    }
    return {};
}

std::optional<SiteGuard::Threat> SiteGuard::listed(const QUrl& url) const {
    Threat threat{};
    if (match(url, &threat).isEmpty()) return std::nullopt;
    return threat;
}

std::optional<SiteGuard::Threat> SiteGuard::check(const QUrl& url) const {
    Threat threat{};
    const QByteArray entry = match(url, &threat);
    if (entry.isEmpty() || allowed_.contains(entry)) return std::nullopt;
    return threat;
}

void SiteGuard::allow(const QUrl& url) {
    if (const QByteArray entry = match(url); !entry.isEmpty()) allowed_.insert(entry);
}

int SiteGuard::size() const {
    int total = 0;
    for (const List& list : lists_) total += int(list.hosts.size());
    return total;
}

QDateTime SiteGuard::updated() const {
    QDateTime oldest;
    for (const List& list : lists_) {
        if (!list.fetched.isValid()) return {};
        if (!oldest.isValid() || list.fetched < oldest) oldest = list.fetched;
    }
    return oldest;
}

}  // namespace aura
