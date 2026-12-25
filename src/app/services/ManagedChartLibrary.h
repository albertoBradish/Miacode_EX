#pragma once

#include <QStringList>
#include <QSet>
#include <QHash>
#include <atomic>
#include <functional>
#include <QJsonArray>
#include <QJsonObject>

namespace miacode::library {
inline const QString utageSuffix = QStringLiteral("[宴]");
QString catalogIdFromPath(const QString& path);
bool hasUtageMetadata(const QString& title, const QString& genre);
bool isManagedLibrary(const QString& root);

QString librarySettingsFile(const QString& root);
QString libraryCategoryFile(const QString& root);
// Published only with a completed scan. Catalog commands can then reuse the
// discovered paths under the import lock without walking the tree on the UI thread.
struct LibraryIndex {
    QString root;
    QJsonObject settings;
    QJsonArray rows;
    QHash<QString, QString> sourceByPath;
    QStringList watchDirectories;
};
inline constexpr int maxWatchDirectories = 512;
inline constexpr int maxWatchFiles = 2048;
struct LibrarySong {
    QString path, pack, origin, id;
    QJsonObject record;
};
QList<LibrarySong> librarySongs(const QString& root, int* skipped = nullptr, bool fullMedia = false,
    const std::atomic_bool* canceled = nullptr, const std::function<void(int)>& progress = {},
    QSet<QString>* packs = nullptr, LibraryIndex* index = nullptr);
bool isLibraryChartText(const QString& text);
bool isBrowsableChart(const QString& root, const QString& path, const QString& text);
QString playbackChartPath(const QString& root, const QJsonObject& record, const std::atomic_bool* canceled = nullptr);
QString existingChartPath(const QString& root, const QString& indexedPath, const QJsonObject& record);
QString editableChartPath(const QString& root, const QString& path, const QJsonObject& record);
bool registerSong(const QString& root, const QString& path, const QString& pack, bool owned = false,
    const LibraryIndex* index = nullptr);
bool unlinkSongs(const QString& root, const QSet<QString>& paths, const LibraryIndex* index = nullptr);
enum class CollectionRemoval { Removed, InUse, Failed };
CollectionRemoval removeCollection(const QString& root, const QString& pack, const QSet<QString>& protectedPaths,
    const LibraryIndex* index = nullptr);
QString safeFolderName(QString name);
QString exportLibrary(const QString& root, const QString& parent, const std::atomic_bool& canceled,
    const std::function<void(int)>& progress, QString* error);
struct ImportResult {
    int imported = 0;
    int existing = 0;
    int merged = 0;
    int conflicts = 0;
    int failed = 0;
    QString firstError;
};

ImportResult importChartFolders(const QString& root, const QStringList& folders, const std::atomic_bool& canceled,
    const QString& targetPack = {}, const QSet<QString>& protectedPaths = {}, bool consolidate = false,
    const std::function<void(int)>& progress = {});
}
