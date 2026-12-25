#pragma once

#include <QFrame>

#include <functional>

QT_BEGIN_NAMESPACE
class QHBoxLayout;
class QLabel;
QT_END_NAMESPACE

namespace aura {

/// A line above the page for messages and questions. Questions wait in a queue; none is lost or answered
/// by itself.
class NoticeBar : public QFrame {
    Q_OBJECT
public:
    struct Choice {
        QString label;
        std::function<void()> run;
    };

    explicit NoticeBar(QWidget* parent = nullptr);

    /// Disappears by itself.
    void inform(const QString& text);
    /// Stays until a choice is made or `owner` is destroyed.
    void ask(QObject* owner, const QString& text, const QList<Choice>& choices);
    /// Withdraws the questions of `owner`.
    void withdraw(QObject* owner);

private:
    struct Notice {
        QObject* owner = nullptr;
        QString text;
        QList<Choice> choices;
    };
    void next();
    void choose(int index);

    QLabel* label_;
    QHBoxLayout* buttons_;
    QList<Notice> queue_;
    int shown_ = 0;
    bool busy_ = false;
};

}  // namespace aura
