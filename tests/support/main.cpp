#include "aura/common/Resources.h"

#include <QApplication>
#include <QStandardPaths>

#include <gtest/gtest.h>

int main(int argc, char** argv) {
    // No display is needed. QT_QPA_PLATFORM=xcb or cocoa shows the windows of the tests.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    // Nor is a graphics card: virtual Macs have one whose driver can hang for seconds. "rhi" uses it again.
    if (qEnvironmentVariableIsEmpty("QT_QUICK_BACKEND")) qputenv("QT_QUICK_BACKEND", "software");
    aura::loadResources();
    QStandardPaths::setTestModeEnabled(true);  // never touch the settings of whoever runs the tests
    // The secret service may block or ask for a password. Tests take the key from the environment, or none.
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    qputenv("AURA_SITE_LISTS_URL", "");  // no test downloads the real lists
    qputenv("no_proxy", "127.0.0.1,localhost");
    QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
