#include "aura/common/UrlUtils.h"

#include <QHostAddress>
#include <QRegularExpression>
#include <QStringList>
#include <QUrlQuery>

namespace aura::url {

namespace {

QUrl searchFor(const QString& text, const QString& searchTemplate) {
    QString address = searchTemplate;
    address.replace(QStringLiteral("%1"), QString::fromLatin1(QUrl::toPercentEncoding(text)));
    return {address, QUrl::StrictMode};
}

bool looksLikeHost(const QString& host) {
    if (host == QLatin1String("localhost")) return true;
    QHostAddress address;
    if (host.count(QLatin1Char('.')) == 3 && address.setAddress(host)) return true;
    if (host.startsWith(QLatin1Char('['))) return address.setAddress(host.mid(1, host.size() - 2));
    static const QRegularExpression name(
        QStringLiteral(
            "^([\\p{L}\\p{N}_]([\\p{L}\\p{N}_-]*[\\p{L}\\p{N}])?\\.)+(\\p{L}{2,}|xn--[a-z0-9-]+)\\.?$"),
        QRegularExpression::UseUnicodePropertiesOption | QRegularExpression::CaseInsensitiveOption);
    return name.match(host).hasMatch();
}

bool looksLikeFileName(const QString& text) {
    static const QStringList extensions{
        QStringLiteral("cpp"), QStringLiteral("hpp"),  QStringLiteral("cc"),  QStringLiteral("h"),
        QStringLiteral("c"),   QStringLiteral("js"),   QStringLiteral("ts"),  QStringLiteral("json"),
        QStringLiteral("txt"), QStringLiteral("html"), QStringLiteral("css"), QStringLiteral("xml"),
        QStringLiteral("yml"), QStringLiteral("yaml"), QStringLiteral("java")};
    return !text.contains(QLatin1Char('/')) &&
           extensions.contains(text.section(QLatin1Char('.'), -1).toLower());
}

}  // namespace

QUrl fromUserInput(const QString& input, const QString& searchTemplate) {
    const QString text = input.trimmed();
    if (text.isEmpty()) return {};

    static const QRegularExpression withScheme(QStringLiteral("^([a-zA-Z][a-zA-Z0-9+.-]*):(.*)$"),
                                               QRegularExpression::DotMatchesEverythingOption);
    if (const auto match = withScheme.match(text); match.hasMatch()) {
        const QString scheme = match.captured(1).toLower();
        if (scheme == QLatin1String("http") || scheme == QLatin1String("https") ||
            scheme == QLatin1String("file")) {
            QUrl url(text, QUrl::TolerantMode);
            if (url.isValid() && (url.isLocalFile() || !url.host().isEmpty())) return url;
            return searchFor(text, searchTemplate);
        }
        if (text == QLatin1String("about:blank")) return {text};
        // "localhost:3000" also has the form scheme:rest. Anything else (javascript:, data:, ...) is searched
        // for, never executed: pasting a script into the address bar is a known self-attack.
        static const QRegularExpression port(QStringLiteral("^\\d{1,5}(/.*)?$"));
        if (!port.match(match.captured(2)).hasMatch()) return searchFor(text, searchTemplate);
    }

    static const QRegularExpression whitespace(QStringLiteral("\\s"));
    if (!text.contains(whitespace)) {
        static const QRegularExpression parts(
            QStringLiteral("^(\\[[0-9a-fA-F:.]+\\]|[^/:?#]+)(:\\d{1,5})?([/?#].*)?$"));
        const auto match = parts.match(text);
        if (match.hasMatch() && looksLikeHost(match.captured(1)) && !looksLikeFileName(text)) {
            const bool local = isPrivateHost(match.captured(1));
            const QUrl url((local ? QStringLiteral("http://") : QStringLiteral("https://")) + text);
            if (url.isValid()) return url;
        }
    }
    return searchFor(text, searchTemplate);
}

bool isWeb(const QUrl& url) {
    return url.isValid() && !url.host().isEmpty() &&
           (url.scheme() == QLatin1String("http") || url.scheme() == QLatin1String("https"));
}

bool isPrivateHost(const QString& rawHost) {
    QString host = rawHost.toLower();
    if (host.startsWith(QLatin1Char('['))) host = host.mid(1, host.size() - 2);
    while (host.endsWith(QLatin1Char('.'))) host.chop(1);
    if (host.isEmpty() || host == QLatin1String("localhost")) return true;
    for (const char* suffix :
         {".localhost", ".local", ".internal", ".lan", ".home", ".home.arpa", ".intranet"}) {
        if (host.endsWith(QLatin1String(suffix))) return true;
    }

    // QHostAddress accepts the inet_aton() spellings (127.1, 0x7f000001, 2130706433) that browsers accept
    // too.
    QHostAddress address;
    if (!address.setAddress(host)) {
        static const QRegularExpression numeric(
            QStringLiteral("^(0x[0-9a-f]*|\\d+)(\\.(0x[0-9a-f]*|\\d+))*$"));
        return !host.contains(QLatin1Char('.')) || numeric.match(host).hasMatch();
    }
    bool isV4 = false;
    const quint32 v4 = address.toIPv4Address(&isV4);  // also unwraps ::ffff:a.b.c.d
    if (isV4) address = QHostAddress(v4);
    if (address.isLoopback() || address.isLinkLocal() || address.isMulticast() || address.isBroadcast())
        return true;
    static const auto ranges = [] {
        QList<QPair<QHostAddress, int>> list;
        for (const char* net : {"0.0.0.0/8", "10.0.0.0/8", "100.64.0.0/10", "172.16.0.0/12", "192.168.0.0/16",
                                "192.0.0.0/24", "198.18.0.0/15", "240.0.0.0/4", "fc00::/7", "::/128"}) {
            list.append(QHostAddress::parseSubnet(QLatin1String(net)));
        }
        return list;
    }();
    for (const auto& range : ranges) {
        if (address.protocol() == range.first.protocol() && address.isInSubnet(range)) return true;
    }
    return false;
}

bool isPrivateContent(const QUrl& url) {
    return !isWeb(url) || isPrivateHost(url.host());
}

bool isInternal(const QUrl& url) {
    return url.isEmpty() || url.scheme() == QLatin1String("qrc") || url.scheme() == QLatin1String("about") ||
           url.scheme() == QLatin1String("chrome-error") || url.scheme() == QLatin1String("data");
}

QUrl warningPage(const QUrl& blocked, const QString& kind) {
    QUrl page(QStringLiteral("qrc:/html/warning.html"));
    const QByteArray address = blocked.adjusted(QUrl::RemoveUserInfo).toEncoded();
    page.setQuery(QStringLiteral("kind=%1&url=").arg(kind) +
                  QString::fromLatin1(QUrl::toPercentEncoding(QString::fromLatin1(address))));
    return page;
}

QUrl blockedAddress(const QUrl& page) {
    if (page.scheme() != QLatin1String("qrc") || page.path() != QLatin1String("/html/warning.html"))
        return {};
    const QUrl url(QUrlQuery(page).queryItemValue(QStringLiteral("url"), QUrl::FullyDecoded));
    return isWeb(url) ? url : QUrl();
}

QString forDisplay(const QUrl& url) {
    if (const QUrl blocked = blockedAddress(url); !blocked.isEmpty()) return blocked.toDisplayString();
    if (url == startPage() || url == QUrl(QStringLiteral("about:blank"))) return {};
    return url.toDisplayString();
}

}  // namespace aura::url
