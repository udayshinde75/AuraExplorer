#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

QT_BEGIN_NAMESPACE
class QApplication;
QT_END_NAMESPACE

namespace aura::theme {

/// Applies the dark palette and style sheet to the whole application.
void apply(QApplication& app);

/// An icon from resources/icons, drawn in the theme's text colour.
QIcon icon(const QString& name);

QColor color(const QString& name);

/// Style sheet for text documents (chat messages), which do not follow the application's style sheet.
QString documentCss();

}  // namespace aura::theme
