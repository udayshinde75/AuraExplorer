#include "aura/ui/PromptEdit.h"

#include <QKeyEvent>
#include <QTextBlock>

#include <algorithm>

namespace aura {

namespace {
constexpr int kMaxLines = 8;
}

PromptEdit::PromptEdit(QWidget* parent) : QPlainTextEdit(parent) {
    setTabChangesFocus(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(this, &QPlainTextEdit::textChanged, this, &PromptEdit::fitHeight);
    fitHeight();
}

void PromptEdit::fitHeight() {
    int lines = 0;
    for (QTextBlock block = document()->begin(); block.isValid() && lines < kMaxLines; block = block.next()) {
        lines += std::max(1, block.layout()->lineCount());
    }
    const int chrome =
        int(document()->documentMargin() * 2) + contentsMargins().top() + contentsMargins().bottom();
    setFixedHeight(fontMetrics().lineSpacing() * std::clamp(lines, 1, kMaxLines) + chrome + 12);
    setVerticalScrollBarPolicy(lines >= kMaxLines ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
}

void PromptEdit::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    fitHeight();
}

void PromptEdit::keyPressEvent(QKeyEvent* event) {
    const bool enter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
    if (enter && !event->modifiers().testFlag(Qt::ShiftModifier)) {
        emit submitted();
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

}  // namespace aura
