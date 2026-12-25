#include "aura/ui/ErrorCard.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>

namespace aura {

ErrorCard::ErrorCard(const QString& message, const QList<Choice>& choices, QWidget* parent) : QFrame(parent) {
    setProperty("notice", true);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(11, 9, 11, 9);
    layout->setSpacing(8);
    auto* label = new QLabel(message, this);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(label);
    if (choices.isEmpty()) return;
    // One below the other: labels name what is sent where and can be long.
    for (const Choice& choice : choices) {
        auto* button = new QPushButton(choice.label, this);
        button->setProperty("primary", choice.primary);
        connect(button, &QPushButton::clicked, this, [this, run = choice.run] {
            setEnabled(false);  // one answer only
            run();
        });
        layout->addWidget(button, 0, Qt::AlignLeft);
    }
}

}  // namespace aura
