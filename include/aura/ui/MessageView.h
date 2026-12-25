#pragma once

#include "aura/ai/ApiTypes.h"

#include <QElapsedTimer>
#include <QFrame>
#include <QTextBrowser>
#include <QTimer>

#include <functional>

QT_BEGIN_NAMESPACE
class QLabel;
class QToolButton;
class QVBoxLayout;
QT_END_NAMESPACE

namespace aura {

/// Shows Markdown written by a model, as tall as its content. Loads nothing: no images, no HTML. Links are
/// reported, never followed.
class MarkdownView : public QTextBrowser {
    Q_OBJECT
public:
    explicit MarkdownView(QWidget* parent = nullptr);
    void setContent(const QString& markdown);

    /// Turns [3] into a link to source 3, except in code.
    static QString linkCitations(const QString& markdown);

protected:
    QVariant loadResource(int type, const QUrl& name) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    void fitHeight();
};

/// What the user asked.
class QuestionView : public QFrame {
    Q_OBJECT
public:
    explicit QuestionView(const QString& text, QWidget* parent = nullptr);
};

/// One answer: text, warnings, sources and what can be done with it.
/// Asks before opening an address that only the model wrote. A page can talk a model into writing a bad one.
void openUnlistedLink(QWidget* parent, const QUrl& url, std::function<void()> open);

class AnswerView : public QFrame {
    Q_OBJECT
public:
    explicit AnswerView(QWidget* parent = nullptr);

    void setMeta(const Answer& meta);
    void append(const QString& text);
    void finish(const Answer& answer);
    void markStopped();
    const Answer& answer() const { return answer_; }
    QString text() const { return text_; }
    void showNote(const QString& text);

signals:
    void sourceActivated(const aura::SourceRef& source);
    void linkActivated(const QUrl& url);
    void saveRequested();
    void resized();

private:
    void render();
    void showSources();

    QLabel* header_;
    MarkdownView* body_;
    QLabel* warnings_;
    QToolButton* sourcesToggle_;
    QWidget* sources_;
    QVBoxLayout* sourcesLayout_;
    QWidget* actions_;
    QLabel* note_;
    QTimer renderTimer_;
    QString text_;
    Answer answer_;
};

/// "OpenAI · gpt-…" or "On this device · qwen…".
QString providerLabel(const QString& provider, const QString& model);

}  // namespace aura
