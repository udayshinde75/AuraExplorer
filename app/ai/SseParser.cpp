#include "aura/ai/SseParser.h"

namespace aura {

QList<SseEvent> SseParser::feed(const QByteArray& bytes) {
    buffer_ += bytes;
    QList<SseEvent> events;
    qsizetype start = 0;
    for (qsizetype end = buffer_.indexOf('\n', start); end >= 0; end = buffer_.indexOf('\n', start)) {
        QByteArray line = buffer_.mid(start, end - start);
        start = end + 1;
        if (line.endsWith('\r')) line.chop(1);
        if (line.isEmpty()) {
            if (hasData_) events.append(current_);
            current_ = {};
            hasData_ = false;
            continue;
        }
        const qsizetype colon = line.indexOf(':');
        if (colon == 0) continue;  // comment, used as keep-alive
        const QByteArray field = colon < 0 ? line : line.left(colon);
        QByteArray value = colon < 0 ? QByteArray() : line.mid(colon + 1);
        if (value.startsWith(' ')) value.remove(0, 1);
        if (field == "event") {
            current_.name = value;
        } else if (field == "data") {
            if (hasData_) current_.data += '\n';
            current_.data += value;
            hasData_ = true;
        }
    }
    buffer_.remove(0, start);
    return events;
}

}  // namespace aura
