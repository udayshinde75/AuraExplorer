#pragma once

#include <QByteArray>
#include <QList>

namespace aura {

struct SseEvent {
    QByteArray name;
    QByteArray data;
};

/// Incremental parser for text/event-stream. Input may be cut anywhere, even inside a UTF-8 character.
class SseParser {
public:
    QList<SseEvent> feed(const QByteArray& bytes);

private:
    QByteArray buffer_;
    SseEvent current_;
    bool hasData_ = false;
};

}  // namespace aura
