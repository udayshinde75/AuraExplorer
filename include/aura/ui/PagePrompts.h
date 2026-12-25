#pragma once

#include <QtGlobal>

QT_BEGIN_NAMESPACE
class QWidget;
QT_END_NAMESPACE

namespace aura {

class NoticeBar;
class Tab;

/// Connects what a page may ask the user for (permissions, a login for the site) and reports its problems.
/// Agent pages ask for nothing: they are refused before they get here.
void connectPagePrompts(Tab& tab, NoticeBar& notices, QWidget& window);

}  // namespace aura
