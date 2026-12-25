#pragma once

#include <QScrollArea>

QT_BEGIN_NAMESPACE
class QVBoxLayout;
QT_END_NAMESPACE

namespace aura {

/// A scrolling column of messages. Follows new content, unless the user has scrolled up to read.
class MessageList : public QScrollArea {
    Q_OBJECT
public:
    explicit MessageList(QWidget* parent = nullptr);

    void add(QWidget* widget);
    void clear();
    int count() const;
    void scrollToEnd();

private:
    QVBoxLayout* column_;
    bool following_ = true;
};

}  // namespace aura
