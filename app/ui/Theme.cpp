#include "aura/ui/Theme.h"

#include <QApplication>
#include <QFile>
#include <QHash>
#include <QIconEngine>
#include <QPainter>
#include <QPalette>
#include <QStyleFactory>
#include <QSvgRenderer>

#include <algorithm>

namespace aura::theme {

namespace {

const QHash<QString, QString>& colors() {
    static const QHash<QString, QString> values{{QStringLiteral("bg"), QStringLiteral("#1a1d23")},
                                                {QStringLiteral("strip"), QStringLiteral("#131519")},
                                                {QStringLiteral("tab"), QStringLiteral("#1f232a")},
                                                {QStringLiteral("raised"), QStringLiteral("#22262e")},
                                                {QStringLiteral("field"), QStringLiteral("#15171c")},
                                                {QStringLiteral("hover"), QStringLiteral("#2a2f38")},
                                                {QStringLiteral("selected"), QStringLiteral("#303641")},
                                                {QStringLiteral("selection"), QStringLiteral("#2f5d52")},
                                                {QStringLiteral("line"), QStringLiteral("#2d323c")},
                                                {QStringLiteral("scroll"), QStringLiteral("#3b424e")},
                                                {QStringLiteral("text"), QStringLiteral("#e4e6eb")},
                                                {QStringLiteral("dim"), QStringLiteral("#a0a7b3")},
                                                {QStringLiteral("faint"), QStringLiteral("#6b7280")},
                                                {QStringLiteral("accent"), QStringLiteral("#7fd1b9")},
                                                {QStringLiteral("accenthover"), QStringLiteral("#95dcc7")},
                                                {QStringLiteral("onaccent"), QStringLiteral("#10231d")},
                                                {QStringLiteral("warn"), QStringLiteral("#e0b15e")},
                                                {QStringLiteral("error"), QStringLiteral("#ec8a80")},
                                                {QStringLiteral("noticebg"), QStringLiteral("#28241b")}};
    return values;
}

QString fill(QString text) {
    // Longest names first: @accenthover before @accent.
    QStringList names = colors().keys();
    std::sort(names.begin(), names.end(),
              [](const QString& a, const QString& b) { return a.size() > b.size(); });
    for (const QString& name : std::as_const(names))
        text.replace(QLatin1Char('@') + name, colors().value(name));
    return text;
}

/// Renders the SVG at whatever size and pixel ratio is asked for, in a colour that follows the state.
class SvgIconEngine : public QIconEngine {
public:
    explicit SvgIconEngine(QByteArray source) : source_(std::move(source)) {}

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override {
        const QString name = mode == QIcon::Disabled ? QStringLiteral("faint")
                             : state == QIcon::On    ? QStringLiteral("accent")
                                                     : QStringLiteral("text");
        QByteArray svg = source_;
        QSvgRenderer renderer(svg.replace("currentColor", colors().value(name).toLatin1()));
        renderer.render(painter, rect);
    }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap pixmap(size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        paint(&painter, QRect(QPoint(0, 0), size), mode, state);
        return pixmap;
    }
    QIconEngine* clone() const override { return new SvgIconEngine(source_); }

private:
    QByteArray source_;
};

}  // namespace

QColor color(const QString& name) {
    return {colors().value(name)};
}

QIcon icon(const QString& name) {
    QFile file(QStringLiteral(":/icons/%1.svg").arg(name));
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QIcon(new SvgIconEngine(file.readAll()));
}

void apply(QApplication& app) {
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QPalette palette;
    palette.setColor(QPalette::Window, color(QStringLiteral("bg")));
    palette.setColor(QPalette::WindowText, color(QStringLiteral("text")));
    palette.setColor(QPalette::Base, color(QStringLiteral("field")));
    palette.setColor(QPalette::AlternateBase, color(QStringLiteral("raised")));
    palette.setColor(QPalette::Text, color(QStringLiteral("text")));
    palette.setColor(QPalette::Button, color(QStringLiteral("raised")));
    palette.setColor(QPalette::ButtonText, color(QStringLiteral("text")));
    palette.setColor(QPalette::Highlight, color(QStringLiteral("selection")));
    palette.setColor(QPalette::HighlightedText, color(QStringLiteral("text")));
    palette.setColor(QPalette::Link, color(QStringLiteral("accent")));
    palette.setColor(QPalette::PlaceholderText, color(QStringLiteral("faint")));
    QApplication::setPalette(palette);
    QFile file(QStringLiteral(":/theme.qss"));
    if (file.open(QIODevice::ReadOnly)) app.setStyleSheet(fill(QString::fromUtf8(file.readAll())));
}

QString documentCss() {
    return fill(
        QStringLiteral("a { color: @accent; text-decoration: none; }"
                       "code, pre { font-family: 'JetBrains Mono', Menlo, monospace; font-size: 12px; }"
                       "th, td { padding: 4px 8px; }"));
}

}  // namespace aura::theme
