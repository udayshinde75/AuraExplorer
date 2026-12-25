#pragma once

#include <QString>
#include <QUrl>

namespace aura::url {

/// Turns what the user typed into an address: a URL, a host name, or a web search.
/// `searchTemplate` contains %1 where the encoded search words go.
QUrl fromUserInput(const QString& text, const QString& searchTemplate);

/// http or https with a host.
bool isWeb(const QUrl& url);

/// This computer, a private network, or a name that only exists on one. Also for unusual spellings of
/// addresses such as 127.1 or 0x7f000001.
bool isPrivateHost(const QString& host);

/// Content from here belongs to the user and not to the public web: local files and private hosts.
bool isPrivateContent(const QUrl& url);

/// AURA's own pages, for which nothing is recorded or extracted.
bool isInternal(const QUrl& url);

/// The page that takes the place of a dangerous site, and the way back from it to that site's address.
/// `kind` is "phishing" or "malware". blockedAddress() is empty for every other page.
QUrl warningPage(const QUrl& blocked, const QString& kind);
QUrl blockedAddress(const QUrl& page);

/// What the address bar shows.
QString forDisplay(const QUrl& url);

inline const QUrl& startPage() {
    static const QUrl page(QStringLiteral("qrc:/html/start.html"));
    return page;
}

}  // namespace aura::url
