#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QUrl>

namespace aura {

struct PageSection {
    QString heading;
    int level = 0;
    QString text;
};

/// What was read from a page. Clean text only, never a DOM; `html` is set only if scripts could not run,
/// and is cleaned by the backend.
struct PageContent {
    QUrl url;
    QString title;
    QString description;
    QString language;
    QString selection;
    QList<PageSection> sections;
    QString html;
    bool truncated = false;
    bool isPrivate = false;

    bool isEmpty() const { return sections.isEmpty() && html.isEmpty() && selection.isEmpty(); }
    qsizetype textLength() const;
    QJsonObject toJson() const;
    static PageContent fromJson(const QJsonObject& json);
};

}  // namespace aura
