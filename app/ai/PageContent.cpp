#include "aura/ai/PageContent.h"

#include <QJsonArray>

namespace aura {

qsizetype PageContent::textLength() const {
    qsizetype total = 0;
    for (const PageSection& section : sections) total += section.heading.size() + section.text.size();
    return total;
}

QJsonObject PageContent::toJson() const {
    QJsonArray list;
    for (const PageSection& section : sections) {
        list.append(QJsonObject{{QStringLiteral("heading"), section.heading},
                                {QStringLiteral("level"), section.level},
                                {QStringLiteral("text"), section.text}});
    }
    // Credentials and the fragment are of no use to a model and can be sensitive.
    const QUrl clean = url.adjusted(QUrl::RemoveUserInfo | QUrl::RemoveFragment);
    return {{QStringLiteral("url"), QString::fromUtf8(clean.toEncoded()).left(4096)},
            {QStringLiteral("title"), title},
            {QStringLiteral("description"), description},
            {QStringLiteral("language"), language},
            {QStringLiteral("selection"), selection},
            {QStringLiteral("sections"), list},
            {QStringLiteral("html"), html},
            {QStringLiteral("truncated"), truncated},
            {QStringLiteral("private"), isPrivate}};
}

PageContent PageContent::fromJson(const QJsonObject& json) {
    PageContent page;
    page.url = QUrl(json.value(QStringLiteral("url")).toString());
    page.title = json.value(QStringLiteral("title")).toString().left(2000);
    page.description = json.value(QStringLiteral("description")).toString().left(8000);
    page.language = json.value(QStringLiteral("language")).toString().left(64);
    page.selection = json.value(QStringLiteral("selection")).toString().left(100000);
    page.truncated = json.value(QStringLiteral("truncated")).toBool();
    const QJsonArray sections = json.value(QStringLiteral("sections")).toArray();
    for (const QJsonValue& value : sections) {
        const QJsonObject section = value.toObject();
        page.sections.append({section.value(QStringLiteral("heading")).toString().left(1000),
                              qBound(0, section.value(QStringLiteral("level")).toInt(), 6),
                              section.value(QStringLiteral("text")).toString()});
    }
    return page;
}

}  // namespace aura
