#pragma once

#include <QFrame>

#include <functional>

namespace aura {

/// What went wrong and what the user can do about it. Every way on is a button; nothing happens by itself.
class ErrorCard : public QFrame {
    Q_OBJECT
public:
    struct Choice {
        QString label;
        std::function<void()> run;
        bool primary = false;
    };

    ErrorCard(const QString& message, const QList<Choice>& choices, QWidget* parent = nullptr);
};

}  // namespace aura
