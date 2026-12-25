#include "app/ui/chrome/ShortcutBinding.h"
#include "app/services/ShortcutRegistry.h"

#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QTemporaryDir>
#include <QtQuickTest/quicktest.h>

// The floating dock instantiates the same native shortcut item as the main window.
class WorkbenchSetup final : public QObject
{
    Q_OBJECT
    QTemporaryDir storage_;
    miacode::ui::ShortcutRegistry registry_{storage_.filePath("shortcuts.json")};
    miacode::ui::ShortcutModel shortcuts_{registry_};
public slots:
    void applicationAvailable()
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        qmlRegisterType<miacode::ui::ShortcutBinding>("MiaCode.UI", 1, 0, "ShortcutBinding");
    }
    void qmlEngineAvailable(QQmlEngine* engine)
    {
        engine->rootContext()->setContextProperty(QStringLiteral("testShortcuts"), &shortcuts_);
    }
};

QUICK_TEST_MAIN_WITH_SETUP(workbench, WorkbenchSetup)

#include "QmlWorkbenchDockSpec.moc"
