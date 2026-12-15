#include "common/RuntimePaths.h"

#include <QDir>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QUuid>
#include <QFile>
#include <QCoreApplication>
#include <QSettings>
#ifdef Q_OS_MACOS
#include <mach-o/dyld.h>
#endif

namespace miacode::runtime_paths {
namespace {

QString initializedRoot;
QString initializedWorkspace;

QString childDirectory(const QString& name)
{
    if (initializedRoot.isEmpty()) {
        return {};
    }
    return QDir(initializedRoot).filePath(name);
}

bool fail(QString* error, const QString& message)
{
    if (error != nullptr) {
        *error = message;
    }
    return false;
}

bool plainMarkerEquals(const QString& path, const QByteArray& value)
{
    const QFileInfo info(path);
    QFile file(path);
    return info.isFile() && !info.isSymLink() && file.open(QIODevice::ReadOnly)
        && file.read(128).trimmed() == value && file.atEnd();
}

#ifdef Q_OS_MACOS
bool markedStickingBundle(QString* bundleDirectory = nullptr)
{
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    QByteArray buffer(qsizetype(size), '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) return false;
    const QString executable = QFileInfo(QString::fromUtf8(buffer.constData())).canonicalFilePath();
    QDir directory(QFileInfo(executable).absolutePath());
    if (executable.isEmpty() || directory.dirName() != QLatin1String("MacOS")) return false;
    directory.cdUp();
    if (directory.dirName() != QLatin1String("Contents")
        || !plainMarkerEquals(directory.filePath(QStringLiteral("Resources/StickingPackage.marker")),
            QByteArrayLiteral("MiaCodeSticking.package.v1"))) return false;
    directory.cdUp();
    if (!directory.dirName().endsWith(QLatin1String(".app"))) return false;
    if (bundleDirectory) *bundleDirectory = directory.canonicalPath();
    return true;
}
#endif

}  // namespace

bool initializePackagedRuntime(QString* error)
{
#ifdef Q_OS_MACOS
    if (qEnvironmentVariableIsSet("MIACODE_HAND_ORDER_RUNTIME_ROOT")) return true;
    if (!markedStickingBundle())
        return fail(error, QStringLiteral("a marked Sticking .app or explicit MIACODE_HAND_ORDER_RUNTIME_ROOT is required"));
    const QString workspace = QDir::home().filePath(QStringLiteral("Library/Application Support/MiaCodeSticking"));
    const QFileInfo previous(workspace);
    if (previous.isSymLink() || (previous.exists() && !previous.isDir()))
        return fail(error, QStringLiteral("Sticking application support directory is redirected or invalid"));
    if (!QDir().mkpath(workspace))
        return fail(error, QStringLiteral("cannot create the Sticking application support directory"));
    const QString markerPath = QDir(workspace).filePath(QStringLiteral("StickingPackage.marker"));
    if (!QFileInfo::exists(markerPath)) {
        if (previous.exists() && !QDir(workspace).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System).isEmpty())
            return fail(error, QStringLiteral("existing unmarked application support data cannot be adopted"));
        QFile marker(markerPath);
        const QByteArray identity = QByteArrayLiteral("MiaCodeSticking.runtime.v1\n");
        if (!marker.open(QIODevice::WriteOnly | QIODevice::NewOnly) || marker.write(identity) != identity.size())
            return fail(error, QStringLiteral("cannot create the Sticking runtime owner marker"));
    }
    if (!plainMarkerEquals(markerPath, QByteArrayLiteral("MiaCodeSticking.runtime.v1")))
        return fail(error, QStringLiteral("Sticking application support directory has a foreign owner marker"));
    if (!qputenv("MIACODE_HAND_ORDER_RUNTIME_ROOT", QDir(workspace).filePath(QStringLiteral("runtime")).toUtf8()))
        return fail(error, QStringLiteral("cannot configure the Sticking runtime environment"));
#else
    Q_UNUSED(error);
#endif
    return true;
}

bool initializeFromEnvironment(QString* error)
{
    const QString requested = qEnvironmentVariable("MIACODE_HAND_ORDER_RUNTIME_ROOT").trimmed();
    if (requested.isEmpty()) {
        return fail(error, QStringLiteral("MIACODE_HAND_ORDER_RUNTIME_ROOT is required"));
    }

    const QFileInfo requestedInfo(QDir::cleanPath(requested));
    if (!requestedInfo.isAbsolute() || requestedInfo.isSymLink()
        || QFileInfo(requestedInfo.absolutePath()).isSymLink()) {
        return fail(error, QStringLiteral("runtime root must be an absolute Sticking runtime directory"));
    }

    QDir workspace = requestedInfo.dir();
    bool portablePackage =
        requestedInfo.fileName() == QLatin1String("runtime")
        && plainMarkerEquals(workspace.filePath(QStringLiteral("StickingPackage.marker")),
            QByteArrayLiteral("MiaCodeSticking portable package v1"))
        && QFileInfo::exists(workspace.filePath(QStringLiteral("app/MiaCode.exe")));
#ifdef Q_OS_MACOS
    QString bundle;
    if (requestedInfo.fileName() == QLatin1String("runtime") && markedStickingBundle(&bundle)) {
        const bool ownedApplicationSupport = plainMarkerEquals(
            workspace.filePath(QStringLiteral("StickingPackage.marker")), QByteArrayLiteral("MiaCodeSticking.runtime.v1"));
        const bool adjacentMarkedPackage = QDir(QFileInfo(bundle).absolutePath()).canonicalPath() == workspace.canonicalPath()
            && plainMarkerEquals(workspace.filePath(QStringLiteral("StickingPackage.marker")), QByteArrayLiteral("MiaCodeSticking.package.v1"));
        portablePackage |= ownedApplicationSupport || adjacentMarkedPackage;
    }
#endif
    const bool developmentWorkspace = !portablePackage && workspace.dirName() == QLatin1String("runtime")
        && workspace.cdUp()
        && ((QFileInfo::exists(workspace.filePath(QStringLiteral("baseline.json")))
                && QFileInfo::exists(workspace.filePath(QStringLiteral("source/AGENTS.md"))))
            || (QFileInfo::exists(workspace.filePath(QStringLiteral("src/app/main.cpp")))
                && QFileInfo::exists(workspace.filePath(QStringLiteral("CMakeLists.txt")))
                && plainMarkerEquals(workspace.filePath(QStringLiteral("StickingPackage.marker")),
                    QByteArrayLiteral("MiaCodeSticking portable package v1"))))
        && plainMarkerEquals(QDir(requestedInfo.absoluteFilePath()).filePath(QStringLiteral(".sticking-runtime")),
            QByteArrayLiteral("MiaCodeSticking.runtime.v1"));
    if (!developmentWorkspace && !portablePackage) {
        return fail(error, QStringLiteral("runtime root parent is not a Sticking workspace or package"));
    }

    const QString root = requestedInfo.absoluteFilePath();
    if (!initializedRoot.isEmpty()) {
        if (initializedRoot.compare(root, Qt::CaseInsensitive) == 0) {
            return true;
        }
        return fail(error, QStringLiteral("runtime root was already initialized differently"));
    }

    if (!QDir().mkpath(root)) {
        return fail(error, QStringLiteral("cannot create runtime root: %1").arg(root));
    }

    const QString canonicalRoot = QFileInfo(root).canonicalFilePath();
    const QString expectedRoot = QDir(workspace.canonicalPath()).filePath(portablePackage ? QStringLiteral("runtime")
        : QStringLiteral("runtime/") + requestedInfo.fileName());
    if (canonicalRoot.isEmpty()
        || canonicalRoot.compare(QDir::cleanPath(expectedRoot), Qt::CaseInsensitive) != 0) {
        return fail(error, QStringLiteral("runtime root resolves outside its Sticking directory: %1").arg(root));
    }

    for (const QString& name : {QStringLiteral("config"), QStringLiteral("cache"),
                                QStringLiteral("data"), QStringLiteral("logs"),
                                QStringLiteral("temp")}) {
        const QString path = QDir(canonicalRoot).filePath(name);
        if (!QDir().mkpath(path)) {
            return fail(error, QStringLiteral("cannot create runtime directory: %1").arg(path));
        }
        const QString canonicalPath = QFileInfo(path).canonicalFilePath();
        if (canonicalPath.compare(path, Qt::CaseInsensitive) != 0) {
            return fail(error, QStringLiteral("runtime directory resolves outside its Sticking directory: %1").arg(path));
        }
    }

    const QString exports = QDir(workspace.canonicalPath()).filePath(QStringLiteral("exports"));
    if (!QDir().mkpath(exports)
        || QFileInfo(exports).canonicalFilePath().compare(exports, Qt::CaseInsensitive) != 0) {
        return fail(error, QStringLiteral("cannot prepare Sticking exports directory: %1").arg(exports));
    }

    initializedRoot = canonicalRoot;
    initializedWorkspace = workspace.canonicalPath();
    return true;
}

bool configureProcessEnvironment(QString* error)
{
    if (initializedRoot.isEmpty()) return fail(error, QStringLiteral("Sticking runtime root is not initialized"));
    for (const char* key : {"MIACODE_OPLOG_SHADOW_PATH", "MIACODE_RUNTIME_LOG_PATH", "MIACODE_AUDIO_LOG_PATH",
        "MIACODE_EXPORT_LOG_PATH", "MIACODE_STARTUP_LOG_PATH", "MIACODE_FATAL_LOG_PATH",
        "MIACODE_OPERATION_LOG_PATH", "MIACODE_PV_MEMORY_LOG_PATH", "MIACODE_PREVIEW_PROFILE_PATH"})
        if (!qunsetenv(key)) return fail(error, QStringLiteral("cannot clear inherited log override: %1").arg(QString::fromLatin1(key)));
    if (!qputenv("MIACODE_LOG_DIR", logDirectory().toUtf8()))
        return fail(error, QStringLiteral("cannot set the Sticking log directory"));
    const QByteArray temporary = tempDirectory().toUtf8();
    for (const char* key : {"TEMP", "TMP", "TMPDIR"})
        if (!qputenv(key, temporary)) return fail(error, QStringLiteral("cannot set Sticking temporary directory: %1").arg(QString::fromLatin1(key)));
    QCoreApplication::setOrganizationName(QStringLiteral("MiaCodeSticking"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("handorder.miacode.local"));
    QCoreApplication::setApplicationName(QStringLiteral("MiaCodeSticking"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, configDirectory());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, configDirectory());
    return true;
}

QString rootDirectory() { return initializedRoot; }
QString workspaceDirectory() { return initializedWorkspace; }
QString configDirectory() { return childDirectory(QStringLiteral("config")); }
QString configFile(const char* fileName)
{
    const QString directory = configDirectory();
    return directory.isEmpty() ? QString() : QDir(directory).filePath(QString::fromLatin1(fileName));
}
QString cacheDirectory() { return childDirectory(QStringLiteral("cache")); }
QString dataDirectory() { return childDirectory(QStringLiteral("data")); }
QString logDirectory() { return childDirectory(QStringLiteral("logs")); }
QString tempDirectory() { return childDirectory(QStringLiteral("temp")); }
QString temporaryFile(const QString& fileName)
{
    const QString directory = tempDirectory();
    if (directory.isEmpty()) return {};
    const QString name = QUuid::createUuid().toString(QUuid::WithoutBraces)
        + QLatin1Char('-') + QFileInfo(fileName).fileName();
    return QDir(directory).filePath(name);
}
QString exportsDirectory()
{
    const QString workspace = workspaceDirectory();
    return workspace.isEmpty() ? QString() : QDir(workspace).filePath(QStringLiteral("exports"));
}

QString projectDirectoryForChart(const QString& chartFilePath)
{
    if (initializedRoot.isEmpty() || chartFilePath.trimmed().isEmpty()) {
        return {};
    }
    const QFileInfo chartInfo(chartFilePath);
    const QFileInfo directoryInfo(chartInfo.absolutePath());
    const QString directory = directoryInfo.canonicalFilePath().isEmpty()
        ? directoryInfo.absoluteFilePath() : directoryInfo.canonicalFilePath();
    const QByteArray hash = QCryptographicHash::hash(
        QDir::cleanPath(directory).toUtf8(), QCryptographicHash::Sha256).toHex();
    return QDir(dataDirectory()).filePath(
        QStringLiteral("projects/%1").arg(QString::fromLatin1(hash)));
}

}  // namespace miacode::runtime_paths
