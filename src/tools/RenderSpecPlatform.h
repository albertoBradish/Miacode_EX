#pragma once

#include <QtGlobal>

#ifdef Q_OS_WIN
#include <QDir>
#include <QPluginLoader>
#include <QTextStream>
#endif

namespace miacode::testing {

// Render tests need a native graphics context even when rendering to an image.
// Run before QGuiApplication: a missing QPA plugin otherwise raises a modal
// Windows startup error, which can block a whole unattended test run.
inline bool prepareRenderPlatform(bool openGL = true)
{
#ifdef Q_OS_WIN
    const QString root = QString::fromUtf8(MIACODE_QT_SPEC_PLUGINS);
    const QString platforms = QDir(root).filePath("platforms");
    const auto plugin = QDir(platforms).filePath(
#ifdef QT_DEBUG
        "qwindowsd.dll"
#else
        "qwindows.dll"
#endif
    );
    qputenv("QT_PLUGIN_PATH", root.toUtf8());
    qputenv("QT_QPA_PLATFORM_PLUGIN_PATH", platforms.toUtf8());
    qputenv("QT_QPA_PLATFORM", "windows");
    qunsetenv("QT_QUICK_BACKEND");
    if (openGL) {
        qputenv("QT_OPENGL", "desktop");
        qputenv("QSG_RHI_BACKEND", "opengl");
    }
    QPluginLoader loader(plugin);
    if (!loader.load()) {
        QTextStream(stderr) << "Qt Windows platform plugin unavailable: " << plugin
                            << " (" << loader.errorString() << ")\n";
        return false;
    }
#else
    Q_UNUSED(openGL);
#endif
    return true;
}

} // namespace miacode::testing
