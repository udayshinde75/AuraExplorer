#pragma once

#include <QString>

namespace aura {

/// "1 page", "3 pages". The interface is English only so far, so no translation file provides plurals.
inline QString counted(qsizetype count, const char* singular) {
    return QStringLiteral("%1 %2%3").arg(count).arg(QLatin1String(singular),
                                                    count == 1 ? QString() : QStringLiteral("s"));
}

/// Lets long addresses wrap: labels break lines only at spaces, so one of them would widen the whole panel.
inline QString breakable(const QString& text) {
    QString result;
    qsizetype run = 0;
    for (const QChar c : text) {
        result += c;
        run = c.isSpace() ? 0 : run + 1;
        const bool good = run >= 12 && !c.isLetterOrNumber() && !c.isSurrogate();
        if (good || (run >= 40 && !c.isHighSurrogate())) {
            result += QChar(0x200B);
            run = 0;
        }
    }
    return result;
}

}  // namespace aura
