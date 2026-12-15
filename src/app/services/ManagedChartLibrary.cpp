#include "app/services/ManagedChartLibrary.h"
#include "app/services/ChartLibraryFiles.h"
#include "app/services/StickingChartCopy.h"
#include "core/chart/document/SimaiDocument.h"
#include "core/chart/ChartAssetPaths.h"

#include "app/services/LibraryImportIndex.h"
#include <QLockFile>
#include "common/RuntimePaths.h"
#include "core/chart/document/AdvancedMetadata.h"
#include <QDirIterator>
#include <QDateTime>
#include <QUuid>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryDir>
#include <algorithm>

namespace miacode::library {
namespace {
    const QString marker = QStringLiteral("miacode-library.json");

    bool writeFile(const QString& path, const QByteArray& bytes)
    {
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
    }

    QString fingerprint(const QString& text) { return QString::fromLatin1(digest(text.toUtf8()).toHex().left(16)); }

    bool realDirectory(const QString& path)
    {
        const QFileInfo info(path);
        return info.isDir() && !info.isSymLink()
            && QDir::cleanPath(info.absoluteFilePath())
                   .compare(info.canonicalFilePath(),
#ifdef Q_OS_WIN
                       Qt::CaseInsensitive
#else
                       Qt::CaseSensitive
#endif
                       )
            == 0;
    }

    bool insideLibrary(QString path)
    {
        QDir directory(path);
        do {
            if (directory.exists(".better-library.json") || directory.exists(marker)
                || !directory.entryList({"*.miabundle"}, QDir::Files).isEmpty())
                return true;
        } while (directory.cdUp());
        return false;
    }

    const auto formatName = QStringLiteral("BetterMiacode.ChartLibrary");
    QJsonObject jsonFile(const QString& path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly) || file.size() > 128 * 1024 * 1024)
            return {};
        return QJsonDocument::fromJson(file.readAll()).object();
    }
    QString relativeSource(const QString& root, const QString& path)
    {
        const auto relative = QDir(root).relativeFilePath(path);
        return relative.startsWith("../") ? path : relative;
    }

    QStringList directoryCharts(const QString& root)
    {
        const QDir dir(root);
        QStringList paths;
        for (const auto& folder : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
            if (folder.isJunction() || folder.fileName().startsWith('.')) continue;
            const QString path = folder.fileName() + "/maidata.txt";
            if (withinRoot(root, dir.filePath(path)) && QFileInfo(dir.filePath(path)).isFile())
                paths.append(path);
        }
        return paths;
    }

    QJsonArray records(const QString& root)
    {
        const QDir dir(root);
        const auto localSettings = librarySettingsFile(root);
        const auto state = jsonFile(QFileInfo::exists(localSettings) ? localSettings : dir.filePath(".better-library.json"));
        auto rows = state.value("legacyReferences").toArray();
        const auto folders = state.value("folders").toObject();
        if (state.isEmpty()) {
            const auto legacy = dir.entryList({"*.miabundle"}, QDir::Files | QDir::NoSymLinks);
            if (legacy.size() == 1) {
                const auto manifest = jsonFile(dir.filePath(legacy.first()));
                if (manifest.value("format") == formatName && manifest.value("version").toInt() == 2)
                    rows = manifest.value("songs").toArray();
            } else if (jsonFile(dir.filePath(marker)).value("format") == formatName) {
                const QDir packs(dir.filePath("packs"));
                QDirIterator it(packs.path(), QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
                while (it.hasNext()) {
                    const auto path = it.next();
                    if (withinRoot(root, path) && chart_assets::isChartDocumentPath(path))
                        rows.append(QJsonObject{{"sources", QJsonArray{dir.relativeFilePath(path)}},
                            {"pack", packs.relativeFilePath(path).section('/', 0, 0)}});
                }
            }
        }
        QSet<QString> known;
        for (const auto& value : state.value("hidden").toArray()) known.insert(value.toString());
        for (const auto& value : rows)
            for (const auto& source : value.toObject().value("sources").toArray()) known.insert(source.toString());
        for (const auto& path : directoryCharts(root)) {
            if (known.contains(path)) continue;
            auto row = folders.value(path.section('/', 0, 0)).toObject();
            row["sources"] = QJsonArray{path};
            if (!row.contains("pack")) row["pack"] = dir.dirName();
            rows.append(row);
        }
        return rows;
    }

    bool saveLibrarySettings(const QString& root, const QJsonArray& songs, const QJsonArray& previous = {})
    {
        const auto settings = librarySettingsFile(root);
        const QFileInfo info(settings);
        if (settings.isEmpty() || !QDir().mkpath(info.absolutePath()) || info.isSymLink()
            || (info.exists() && jsonFile(settings).isEmpty()))
            return false;
        QSet<QString> included;
        for (const auto& item : songs)
            for (const auto& source : item.toObject().value("sources").toArray()) included.insert(source.toString());
        QJsonArray hidden;
        const auto previousSettings = jsonFile(info.exists() ? settings : QDir(root).filePath(".better-library.json"));
        for (const auto& value : previousSettings.value("hidden").toArray())
            if (!included.contains(value.toString())) hidden.append(value);
        for (const auto& item : previous) {
            const auto sources = item.toObject().value("sources").toArray();
            for (const auto& source : sources) {
                const auto path = source.toString();
                if (!included.contains(path) && !hidden.contains(path) && !QDir::isAbsolutePath(path)
                    && path.count('/') == 1 && path.endsWith("/maidata.txt")) hidden.append(path);
            }
        }
        QJsonObject folders;
        QJsonArray legacy;
        for (const auto& item : songs) {
            auto row = item.toObject();
            const auto sources = row.take("sources").toArray();
            const auto path = sources.first().toString();
            if (sources.size() == 1 && !QDir::isAbsolutePath(path) && path.count('/') == 1
                && path.endsWith("/maidata.txt")) {
                if (row.size() != 1 || row.value("pack").toString() != QDir(root).dirName())
                    folders.insert(path.section('/', 0, 0), row);
            } else legacy.append(item);
        }
        QJsonObject state{{"folders", folders}, {"hidden", hidden}};
        if (!legacy.isEmpty()) state["legacyReferences"] = legacy;
        return writeFile(settings, QJsonDocument(state).toJson());
    }
    QString extractedArchive(
        const QString& raw, const QString& member, const std::atomic_bool& canceled, bool fullMedia)
    {
        const QFileInfo info(raw);
        const auto key = fingerprint(raw + "|" + member + "|" + QString::number(info.size()) + "|"
            + QString::number(info.lastModified().toMSecsSinceEpoch()));
        const QDir cache(QDir(runtime_paths::cacheDirectory()).filePath("library-zip"));
        if (!QDir().mkpath(cache.path()))
            return {};
        QDir target(cache.filePath(key + (fullMedia ? "-play" : "-index")));
        if (!target.exists()) {
            QTemporaryDir staging(cache.filePath(".unpack-XXXXXX"));
            if (!staging.isValid() || !unpackChartZip(raw, staging.path(), canceled, member, fullMedia))
                return {};
            if (QDir().rename(staging.path(), target.path()))
                staging.setAutoRemove(false);
            else if (!target.exists())
                return {};
        }
        return target.path();
    }
    QString resolveSource(
        const QString& root, const QString& reference, const std::atomic_bool& canceled, bool fullMedia)
    {
        if (reference.isEmpty())
            return {};
        const int zip = reference.indexOf("!/");
        const auto raw = QDir::cleanPath(QDir(root).absoluteFilePath(zip < 0 ? reference : reference.left(zip)));
        const QFileInfo info(raw);
        if (!info.isFile() || info.isSymLink() || raw != info.canonicalFilePath())
            return {};
        if (zip < 0)
            return raw;
        const QString member = reference.mid(zip + 2);
        const auto directory = extractedArchive(raw, member, canceled, fullMedia);
        if (directory.isEmpty())
            return {};
        const QDir target(directory);
        const auto path = QDir::cleanPath(target.filePath(member));
        return withinRoot(target.path(), path) && chart_assets::isChartDocumentPath(path) ? path : QString {};
    }
    QString viewKey(const QJsonObject& song) { return fingerprint(song.value("sources").toArray().first().toString()); }
    QString editDir(const QString& root, const QJsonObject& song)
    {
        return QDir(root).filePath(".edits/" + viewKey(song));
    }
    QString workingChart(
        const QString& root, const QJsonObject& song, const std::atomic_bool& canceled, bool fullMedia = false)
    {
        const auto sources = song.value("sources").toArray();
        if (sources.isEmpty())
            return {};
        const auto overridePath = QDir(editDir(root, song)).filePath("maidata.txt");
        const bool edited = withinRoot(root, overridePath);
        QStringList paths;
        for (const auto& value : sources) {
            const auto path = resolveSource(root, value.toString(), canceled, fullMedia);
            if (path.isEmpty())
                return edited ? overridePath : QString {};
            paths << path;
        }
        if (edited) {
            if (fullMedia) {
                QStringList dirs;
                for (const auto& path : paths)
                    dirs << QFileInfo(path).absolutePath();
                const auto contents = QJsonDocument(QJsonArray::fromStringList(dirs)).toJson();
                const auto media = QDir(editDir(root, song)).filePath(".miamedia");
                QFile old(media);
                const bool same = old.open(QIODevice::ReadOnly) && old.readAll() == contents;
                old.close();
                if (!same && !writeFile(media, contents))
                    return {};
            }
            return overridePath;
        }
        if (paths.size() == 1)
            return paths.first();
        QByteArray first;
        QString combined;
        if (!read(paths.first(), &first, nullptr) || !decode(first, &combined, nullptr)
            || !isLibraryChartText(combined))
            return {};
        for (int i = 1; i < paths.size(); ++i) {
            QByteArray bytes;
            QString text, next, detail;
            if (!read(paths[i], &bytes, nullptr) || !decode(bytes, &text, nullptr) || !isLibraryChartText(text))
                return {};
            const auto result = compareCharts(combined, text, next, detail);
            if (result != ImportMatch::Existing && result != ImportMatch::Merged)
                return {};
            combined = next;
        }
        const QDir cache(QDir(runtime_paths::cacheDirectory())
                             .filePath("library-views/" + fingerprint(root) + "/" + viewKey(song)
                                 + (fullMedia ? "-play" : "-index")));
        const QString chart = cache.filePath("maidata.txt");
        const auto bytes = encode(combined, first);
        QStringList directories;
        for (const auto& path : paths)
            directories << QFileInfo(path).absolutePath();
        directories.removeDuplicates();
        const auto media = QJsonDocument(QJsonArray::fromStringList(directories)).toJson(QJsonDocument::Compact);
        auto update = [](const QString& file, const QByteArray& bytes) {
            QFile old(file);
            if (old.open(QIODevice::ReadOnly) && old.readAll() == bytes)
                return true;
            old.close();
            return writeFile(file, bytes);
        };
        if (!QDir().mkpath(cache.path()) || !update(chart, bytes) || !update(cache.filePath(".miamedia"), media))
            return {};
        return chart;
    }
    QString copySongFiles(const QString& sourcePath, const QDir& track, QByteArray bytes, QString text,
        const SimaiDocument& doc, const QString& chartName = QStringLiteral("maidata.txt"))
    {
        const auto chart = track.filePath(chartName);
        QSet<QString> copied;
        auto copy = [&](const QString& path, QString relative) {
            if (path.isEmpty() || copied.contains(relative.toCaseFolded()))
                return true;
            relative = QDir::cleanPath(QDir::fromNativeSeparators(relative));
            if (QDir::isAbsolutePath(relative) || relative == ".." || relative.startsWith("../")
                || relative.contains(':'))
                return false;
            copied.insert(relative.toCaseFolded());
            return track.mkpath(QFileInfo(relative).path()) && QFile::copy(path, track.filePath(relative));
        };
        for (const auto& dir : chart_assets::mediaDirectories(QFileInfo(sourcePath).absolutePath())) {
            const QDir src(dir);
            for (const auto& f : src.entryInfoList(
                     chart_assets::trackCandidateFileNames() + chart_assets::backgroundMediaCandidateFileNames(),
                     QDir::Files | QDir::NoSymLinks))
                if (!copy(f.absoluteFilePath(), f.fileName()))
                    return f.absoluteFilePath();
        }
        if (!doc.videoPath.isEmpty()) {
            const auto video = chart_assets::resolveChartVideoPath(sourcePath, doc.videoPath);
            auto relative = QDir::cleanPath(QDir::fromNativeSeparators(doc.videoPath));
            if (!video.isEmpty()) {
                if (QDir::isAbsolutePath(relative) || relative.startsWith("../") || relative.contains(':')) {
                    relative = QStringLiteral("media/") + safeFolderName(QFileInfo(video).fileName());
                    static const QRegularExpression field(QStringLiteral("^([ \\t]*&video[ \\t]*=)[^\\r\\n]*"),
                        QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
                    const auto match = field.match(text);
                    if (!match.hasMatch())
                        return doc.videoPath;
                    text.replace(match.capturedEnd(1), match.capturedEnd() - match.capturedEnd(1), relative);
                    bytes = encode(text, bytes);
                }
                if (!copy(video, relative))
                    return video;
            }
        }
        if (!writeFile(chart, bytes))
            return chart;
        return {};
    }
    QString numericId(const SimaiDocument& doc, const QString& source)
    {
        bool ok = false;
        int id = metadata::fieldValue(doc, "shortid").toInt(&ok);
        if (!ok) {
            static const QRegularExpression gameId(
                "(?:/谱面/|/music)([0-9]{1,6})/", QRegularExpression::CaseInsensitiveOption);
            id = gameId.match(source).captured(1).toInt(&ok);
        }
        if (!ok || id < 0 || id > 999999)
            return {};
        if (id < 20000 && (doc.title.endsWith("[宴]") || metadata::fieldValue(doc, "genre") == "宴会場"))
            id += 100000;
        else if (id < 10000
            && (doc.title.endsWith("[DX]", Qt::CaseInsensitive)
                || metadata::fieldValue(doc, "cabinet").compare("DX", Qt::CaseInsensitive) == 0))
            id += 10000;
        return QString::number(id);
    }
    QJsonObject songRecord(const QString& source, const QString& pack, bool owned = false)
    {
        QJsonObject row { { "pack", pack }, { "sources", QJsonArray { source } } };
        if (owned)
            row.insert("ownedChart", source);
        return row;
    }

    QString legacyCopyDirectory(const QString& root, const QString& source, const QString& pack)
    {
        const QDir library(root);
        const auto relative = library.relativeFilePath(source).split('/');
        if (relative.size() != 4 || relative[0] != "packs" || relative[1] != pack || relative[3] != "maidata.txt")
            return {};
        static const QRegularExpression copyKey(QStringLiteral("^[0-9a-f]{16}-[0-9a-f]{16}(?:-[0-9a-f]{32})?$"));
        if (!copyKey.match(relative[2]).hasMatch())
            return {};
        const QDir directory(QFileInfo(source).absolutePath());
        const auto marker = directory.filePath("source.json");
        if (!withinRoot(root, marker))
            return {};
        const auto origin = jsonFile(marker).value("path").toString();
        const auto relativeOrigin = library.relativeFilePath(origin);
        if (!QDir::isAbsolutePath(origin)
            || (!relativeOrigin.startsWith("../") && !QDir::isAbsolutePath(relativeOrigin)))
            return {};
        const auto packMarker = library.filePath("packs/" + pack + "/.source");
        QFile file(packMarker);
        if (!withinRoot(root, packMarker) || !file.open(QIODevice::ReadOnly)
            || !QDir::isAbsolutePath(QString::fromUtf8(file.read(32768))))
            return {};
        return directory.path();
    }

    void appendOwnedSongFiles(const QString& root, const QString& path, QSet<QString>& files)
    {
        if (!withinRoot(root, path))
            return;
        files.insert(path);
        const QDir directory(QFileInfo(path).absolutePath());
        const auto candidates = chart_assets::trackCandidateFileNames() + chart_assets::backgroundMediaCandidateFileNames();
        for (const auto& media : directory.entryInfoList(candidates, QDir::Files | QDir::NoSymLinks))
            if (withinRoot(root, media.absoluteFilePath()))
                files.insert(media.absoluteFilePath());
    }
}

bool isLibraryChartText(const QString& text)
{
    bool hasTitle = false;
    QSet<QString> playableSlots;
    static const QRegularExpression chartField(QStringLiteral("^inote_[1-7]$"));
    for (const auto& field : SimaiDocument::parseRawFields(text)) {
        const bool nonblank = !field.value.trimmed().isEmpty();
        if (field.key == "title")
            hasTitle = nonblank;
        else if (chartField.match(field.key).hasMatch()) {
            if (nonblank)
                playableSlots.insert(field.key);
            else
                playableSlots.remove(field.key);
        }
    }
    return hasTitle && !playableSlots.isEmpty();
}

bool isBrowsableChart(const QString& root, const QString& path, const QString& text)
{
    const auto relative = QDir(root).relativeFilePath(path);
    if (!QDir::isAbsolutePath(relative) && !relative.startsWith("../") && relative.count('/') == 1
        && relative.endsWith("/maidata.txt"))
        return !SimaiDocument::parseRawFields(text).isEmpty();
    return isLibraryChartText(text);
}

QString librarySettingsFile(const QString& root)
{
    const QFileInfo folder(root);
    auto path = folder.canonicalFilePath();
    const auto storage = runtime_paths::dataDirectory();
    if (path.isEmpty() || storage.isEmpty()) return {};
#ifdef Q_OS_WIN
    path = path.toCaseFolded();
#endif
    // A different library may later occupy the same path.
    const auto key = digest(path.toUtf8() + '\0' + QByteArray::number(folder.birthTime().toMSecsSinceEpoch())).toHex();
    return QDir(storage).filePath("library-settings/" + QString::fromLatin1(key) + "/settings.json");
}

bool isManagedLibrary(const QString& root)
{
    return !root.isEmpty() && realDirectory(root);
}
QString libraryCategoryFile(const QString& root)
{
    const auto settings = librarySettingsFile(root);
    return settings.isEmpty() ? QString{} : QFileInfo(settings).dir().filePath("categories.json");
}
QString playbackChartPath(const QString& root, const QJsonObject& record, const std::atomic_bool* canceled)
{
    const std::atomic_bool neverCancel{false};
    return workingChart(root, record, canceled ? *canceled : neverCancel, true);
}
QList<LibrarySong> librarySongs(const QString& root, int* skipped, bool fullMedia, const std::atomic_bool* cancel,
    const std::function<void(int)>& progress, QSet<QString>* packs)
{
    QList<LibrarySong> result;
    const std::atomic_bool canceled { false };
    const auto rows = records(root);
    int last = -1, done = 0;
    for (const auto& v : rows) {
        if (cancel && cancel->load())
            break;
        const int percent = 100 * done++ / rows.size();
        if (progress && percent != last) {
            progress(percent);
            last = percent;
        }
        auto row = v.toObject();
        const auto pack = row["pack"].toString();
        if (packs && !pack.isEmpty())
            packs->insert(pack);
        const auto path = workingChart(root, row, cancel ? *cancel : canceled, fullMedia);
        if (path.isEmpty()) {
            if (skipped)
                ++*skipped;
            continue;
        }
        auto origin = row.value("sources").toArray().first().toString();
        result.append({ path, pack, QDir(root).absoluteFilePath(origin), row["id"].toString(), row });
    }
    return result;
}
bool registerSong(const QString& root, const QString& path, const QString& pack, bool owned)
{
    QLockFile lock(QDir(root).filePath(".import.lock"));
    if (!lock.tryLock() || !isManagedLibrary(root) || !withinRoot(root, path))
        return false;
    auto rows = records(root);
    const auto source = relativeSource(root, path);
    for (qsizetype i = 0; i < rows.size(); ++i) {
        auto row = rows[i].toObject();
        if (!row["sources"].toArray().contains(source))
            continue;
        if (row["pack"].toString() != pack || (owned && row["ownedChart"].toString() != source)) {
            row["pack"] = pack;
            if (owned) row["ownedChart"] = source;
            rows[i] = row;
            return saveLibrarySettings(root, rows);
        }
        return true;
    }
    rows.append(songRecord(source, pack, owned));
    return saveLibrarySettings(root, rows);
}

bool unlinkSongs(const QString& root, const QSet<QString>& paths)
{
    QLockFile lock(QDir(root).filePath(".import.lock"));
    if (!lock.tryLock() || !isManagedLibrary(root))
        return false;
    const auto rows = records(root);
    QSet<QString> pending = paths;
    QJsonArray retained;
    for (const auto& value : rows) {
        const auto path = workingChart(root, value.toObject(), false);
        if (!paths.contains(path))
            retained.append(value);
        else
            pending.remove(path);
    }
    return !paths.isEmpty() && pending.isEmpty() && saveLibrarySettings(root, retained, rows);
}

CollectionRemoval removeCollection(const QString& root, const QString& pack, const QSet<QString>& protectedPaths)
{
    const QDir library(root);
    QLockFile lock(library.filePath(".import.lock"));
    if (!lock.tryLock() || !isManagedLibrary(root))
        return CollectionRemoval::Failed;
    const bool wholeLibrary = pack.isEmpty();
    QList<QJsonObject> removed;
    QJsonArray retained;
    QSet<QString> retainedSources, retainedEdits;
    const auto previous = records(root);
    for (const auto& value : previous) {
        const auto row = value.toObject();
        if (wholeLibrary || row["pack"].toString() == pack) {
            removed.append(row);
        } else {
            retained.append(value);
            if (!row["sources"].toArray().isEmpty())
                retainedEdits.insert(editDir(root, row));
            for (const auto& source : row["sources"].toArray())
                retainedSources.insert(QFileInfo(library.absoluteFilePath(source.toString().section("!/", 0, 0)))
                                           .canonicalFilePath());
        }
    }
    if (!wholeLibrary && removed.isEmpty())
        return CollectionRemoval::Failed;

    QSet<QString> files;
    const auto addFile = [&](const QString& path) {
        if (withinRoot(root, path))
            files.insert(path);
    };
    if (wholeLibrary) {
        addFile(library.filePath(".better-library.json"));
        const auto oldMarker = jsonFile(library.filePath(marker));
        if (oldMarker.value("format") == formatName && oldMarker.value("version").toInt() == 1)
            addFile(library.filePath(marker));
    }
    for (const auto& row : removed) {
        const auto sources = row["sources"].toArray();
        if (sources.isEmpty())
            continue;
        const QDir edits(editDir(root, row));
        if (!retainedEdits.contains(edits.path())) {
            const auto chart = edits.filePath("maidata.txt");
            if (!retainedSources.contains(QFileInfo(chart).canonicalFilePath())) {
                appendOwnedSongFiles(root, chart, files);
                addFile(edits.filePath(".miamedia"));
            }
        }
        for (const auto& reference : sources) {
            const auto source = reference.toString();
            if (source.contains("!/"))
                continue;
            const auto path = QDir::cleanPath(library.absoluteFilePath(source));
            if (retainedSources.contains(QFileInfo(path).canonicalFilePath()))
                continue;
            const auto packName = row["pack"].toString();
            const auto legacy = legacyCopyDirectory(root, path, packName);
            if (!legacy.isEmpty()) {
                appendOwnedSongFiles(root, path, files);
                addFile(QDir(legacy).filePath("source.json"));
                addFile(library.filePath("packs/" + packName + "/.source"));
            } else if (row["ownedChart"].toString() == source) {
                const auto parts = library.relativeFilePath(path).split('/');
                const bool ownedSong = parts.last() == "maidata.txt"
                    || (row.value("handOrderArchive").toBool() && parts.last() == QLatin1String(sticking::chartFileName));
                if (parts.size() == 2 && ownedSong)
                    appendOwnedSongFiles(root, path, files);
                else if (parts.size() == 4 && parts[0] == "packs" && parts[1] == packName && parts[3] == "maidata.txt")
                    addFile(path);
            }
        }
    }
    for (const auto& file : files)
        if (protectedPaths.contains(QFileInfo(file).canonicalFilePath()))
            return CollectionRemoval::InUse;

    const auto finishSettings = [&] {
        if (!wholeLibrary) return saveLibrarySettings(root, retained, previous);
        const auto settings = librarySettingsFile(root);
        if (settings.isEmpty()) return false;
        const auto directory = QFileInfo(settings).absoluteDir();
        if (!directory.exists()) return true;
        QTemporaryDir staged(QFileInfo(directory.path()).dir().filePath(".forget-XXXXXX"));
        return realDirectory(directory.path()) && staged.isValid()
            && QDir().rename(directory.path(), staged.filePath("settings"));
    };
    if (files.isEmpty())
        return finishSettings() ? CollectionRemoval::Removed : CollectionRemoval::Failed;
    // Stage owned files so a failed move or manifest update can restore the collection.
    QTemporaryDir staging(library.filePath(".remove-XXXXXX"));
    if (!staging.isValid())
        return CollectionRemoval::Failed;
    const QDir staged(staging.path());
    QStringList moved;
    const auto rollback = [&] {
        for (const auto& relative : moved)
            if (!QFile::rename(staged.filePath(relative), library.filePath(relative)))
                staging.setAutoRemove(false);
        return CollectionRemoval::Failed;
    };
    for (const auto& path : files) {
        const auto relative = library.relativeFilePath(path);
        if (!withinRoot(root, path) || !staged.mkpath(QFileInfo(relative).path())
            || !QFile::rename(path, staged.filePath(relative)))
            return rollback();
        moved.append(relative);
    }
    if (!finishSettings())
        return rollback();
    for (const auto& path : moved) {
        QDir parent = QFileInfo(library.filePath(path)).dir();
        while (parent.path() != library.path() && realDirectory(parent.path()) && QDir().rmdir(parent.path()))
            parent.cdUp();
    }
    return CollectionRemoval::Removed;
}
QString existingChartPath(const QString& root, const QString& indexedPath, const QJsonObject& record)
{
    if (record.value("sources").toArray().isEmpty()) return {};
    const auto overridePath = QDir(editDir(root, record)).filePath("maidata.txt");
    return withinRoot(root, overridePath) ? overridePath : indexedPath;
}

QString editableChartPath(const QString& root, const QString& path, const QJsonObject& record)
{
    // Loose files are edited at their original location. ZIP members and generated
    // merges need a durable working chart only when the user opens them for editing.
    if (!record.isEmpty() && workingChart(root, record, false) == path) {
        const auto sources = record.value("sources").toArray();
        if (withinRoot(root, path))
            return workingChart(root, record, false, true);
        if (sources.size() == 1 && !sources.first().toString().contains("!/"))
            return path;
        const QDir dest(editDir(root, record));
        if (!QDir().mkpath(dest.path()) || !realDirectory(dest.path()))
            return {};
        const auto chart = dest.filePath("maidata.txt");
        QStringList dirs;
        for (const auto& ref : sources)
            dirs << QFileInfo(resolveSource(root, ref.toString(), false, true)).absolutePath();
        if (!writeFile(dest.filePath(".miamedia"), QJsonDocument(QJsonArray::fromStringList(dirs)).toJson()))
            return {};
        return QFile::copy(path, chart) || withinRoot(root, chart) ? chart : QString {};
    }
    return {};
}

ImportResult importChartFolders(const QString& root, const QStringList& folders, const std::atomic_bool& canceled,
    const QString& targetPack, const QSet<QString>& protectedPaths, bool consolidate,
    const std::function<void(int)>& progress)
{
    ImportResult result;
    const auto fail = [&](const QString& path) {
        ++result.failed;
        if (result.firstError.isEmpty())
            result.firstError = path;
    };
    QLockFile lock(QDir(root).filePath(".import.lock"));
    if (!isManagedLibrary(root) || !lock.tryLock()) {
        fail(root);
        return result;
    }
    const auto initial = records(root);
    QJsonArray rows;
    QHash<QString, QByteArray> initialDigests;
    QHash<QString, QJsonArray> initialSources;
    QHash<QString, QList<int>> identities;
    QHash<int, QString> texts;
    QSet<QString> references, ids, assigned;
    int nextId = 0;
    for (const auto& value : initial)
        ids.insert(value.toObject().value("id").toString());
    struct Candidate {
        QString path, origin, pack;
        QJsonObject previous;
        QByteArray zipBytes;
    };
    QList<Candidate> candidates;
    for (const auto& value : initial) {
        const auto row = value.toObject();
        const auto sources = row["sources"].toArray();
        if (sources.isEmpty()) {
            fail(root);
            return result;
        }
        initialSources.insert(sources.first().toString(), sources);
        const auto path = workingChart(root, row, canceled);
        candidates.append({ path, sources.first().toString(), row["pack"].toString(), row });
    }
    if (consolidate)
        std::stable_sort(candidates.begin(), candidates.end(), [&](const auto& a, const auto& b) {
            return protectedPaths.contains(a.path) && !protectedPaths.contains(b.path);
        });
    if (progress)
        progress(0);
    int folderNumber = 0;
    for (const auto& selected : folders) {
        if (progress)
            progress(30 * folderNumber / qMax(1, int(folders.size())));
        const QFileInfo info(selected);
        const QString base = info.canonicalFilePath();
        if (base.isEmpty() || info.isSymLink() || info.isJunction() || base == root
            || base.startsWith(root + QLatin1Char('/'), Qt::CaseInsensitive)) {
            fail(selected);
            ++folderNumber;
            continue;
        }
        const QString pack
            = targetPack.isEmpty() ? (info.isDir() ? info.fileName() : info.completeBaseName()) : targetPack;
        QStringList archives;
        auto scan = [&](const QString& directory) {
            QStringList pending { directory };
            while (!pending.isEmpty() && !canceled.load()) {
                const QDir dir(pending.takeLast());
                for (const auto& f :
                    dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::Name)) {
                    if (canceled.load())
                        break;
                    if (f.isDir()) {
                        if (!f.isJunction() && !f.fileName().startsWith('.')
                            && !f.fileName().startsWith(QStringLiteral("转谱核验"))
                            && f.absoluteFilePath() != root)
                            pending << f.absoluteFilePath();
                    } else if (chart_assets::isChartDocumentPath(f.absoluteFilePath())) {
                        const auto source = f.absoluteFilePath();
                        candidates.append({ f.absoluteFilePath(), relativeSource(root, source), pack, {} });
                    } else if (f.suffix().compare("zip", Qt::CaseInsensitive) == 0)
                        archives << f.absoluteFilePath();
                }
            }
        };
        if (info.isDir())
            scan(base);
        else if (info.suffix().compare("zip", Qt::CaseInsensitive) == 0)
            archives << base;
        else {
            fail(base);
            ++folderNumber;
            continue;
        }
        for (int archiveIndex = 0; archiveIndex < archives.size(); ++archiveIndex) {
            const auto& archive = archives[archiveIndex];
            if (canceled.load())
                break;
            QList<ZipChart> charts;
            if (!inspectChartZip(archive, canceled, &charts, [&](int p) {
                    if (progress)
                        progress((30 * folderNumber + (archiveIndex * 100 + p) * 30 / (100 * archives.size()))
                            / qMax(1, int(folders.size())));
                })) {
                fail(archive);
                continue;
            }
            for (auto& chart : charts)
                candidates.append({ {}, relativeSource(root, archive + "!/" + chart.member), pack, {},
                    std::move(chart.bytes) });
        }
        ++folderNumber;
    }
    int done = 0, last = -1;
    for (const auto& c : candidates) {
        if (canceled.load())
            return {};
        const int percent = 30 + int(69LL * done++ / candidates.size());
        if (progress && percent != last) {
            progress(percent);
            last = percent;
        }
        const bool prior = !c.previous.isEmpty();
        QByteArray bytes = c.zipBytes;
        QString text;
        const bool zipped = !bytes.isEmpty();
        if (!prior && references.contains(c.origin)) {
            ++result.existing;
            continue;
        }
        if ((!zipped && (c.path.isEmpty() || !read(c.path, &bytes, nullptr))) || !decode(bytes, &text, nullptr)) {
            if (prior) {
                rows.append(c.previous);
                for (const auto& ref : c.previous["sources"].toArray())
                    references.insert(ref.toString());
            }
            if (prior || QFileInfo(c.path).fileName().startsWith("maidata"))
                fail(c.origin);
            continue;
        }
        if (!isLibraryChartText(text)) {
            if (prior) {
                rows.append(c.previous);
                for (const auto& ref : c.previous["sources"].toArray())
                    references.insert(ref.toString());
            }
            continue;
        }
        const auto doc = SimaiDocument::fromText(text);
        if (prior) initialDigests.insert(c.origin, digest(bytes));
        const bool handOrderArchive = c.previous.value("handOrderArchive").toBool()
            || (zipped && QFileInfo(c.origin.section("!/", -1)).fileName()
                    .compare(QLatin1String(sticking::chartFileName), Qt::CaseInsensitive) == 0
                && !metadata::fieldValue(doc, QStringLiteral("sticking_time")).trimmed().isEmpty());
        // Each returned hand-order archive is a complete submission for one difficulty.
        const auto key = handOrderArchive ? QString::fromLatin1(digest(bytes).toHex()) : songSignature(text);
        bool matched = false;
        bool blockedMerge = false;
        QString conflict;
        if (!prior || (consolidate && !protectedPaths.contains(c.path))) {
            for (int idx : identities.value(key)) {
                if (handOrderArchive) {
                    ++result.existing;
                    matched = true;
                    break;
                }
                QString combined, detail;
                const auto match = compareCharts(texts.value(idx), text, combined, detail);
                if (match == ImportMatch::NewSong)
                    continue;
                if (match == ImportMatch::Conflict) {
                    conflict = detail;
                    continue;
                }
                auto row = rows[idx].toObject();
                if (match == ImportMatch::Merged) {
                    const auto chart = workingChart(root, row, canceled);
                    if (protectedPaths.contains(chart) || withinRoot(editDir(root, row), chart)
                        || combined.toUtf8().size() > kMaximumFileBytes) {
                        blockedMerge = true;
                        conflict = c.origin;
                        continue;
                    }
                    auto refs = row.value("sources").toArray();
                    auto additions = prior ? c.previous["sources"].toArray() : QJsonArray { c.origin };
                    for (const auto& ref : additions)
                        if (!refs.contains(ref)) {
                            refs.append(ref);
                            references.insert(ref.toString());
                        }
                    row["sources"] = refs;
                    rows[idx] = row;
                    texts[idx] = combined;
                    ++result.merged;
                } else
                    ++result.existing;
                matched = true;
                break;
            }
        }
        if (matched)
            continue;
        if (!conflict.isEmpty()) {
            ++result.conflicts;
            if (result.firstError.isEmpty())
                result.firstError = c.origin + " (&" + conflict + ")";
            if (!prior || (consolidate && !blockedMerge && !protectedPaths.contains(c.path)))
                continue;
        }
        auto row = prior ? c.previous : songRecord(c.origin, c.pack);
        if (handOrderArchive) row["handOrderArchive"] = true;
        auto id = row["id"].toString();
        if (id.isEmpty())
            id = numericId(doc, c.origin);
        if (id.isEmpty() || assigned.contains(id)) {
            const bool dx = doc.title.endsWith("[DX]", Qt::CaseInsensitive)
                || metadata::fieldValue(doc, "cabinet").compare("DX", Qt::CaseInsensitive) == 0;
            const int offset = doc.title.endsWith("[宴]") || metadata::fieldValue(doc, "genre") == "宴会場" ? 100000
                : dx                                                                                        ? 10000
                                                                                                            : 0;
            while (ids.contains(QString::number(offset + nextId)))
                ++nextId;
            id = QString::number(offset + nextId++);
        }
        row["id"] = id;
        ids.insert(id);
        assigned.insert(id);
        for (const auto& ref : row["sources"].toArray())
            references.insert(ref.toString());
        identities[key].append(rows.size());
        texts[rows.size()] = text;
        rows.append(row);
        if (!prior)
            ++result.imported;
    }
    if (canceled.load())
        return {};
    if (rows != initial) {
        const QDir directory(root);
        QTemporaryDir stage(directory.filePath(".import-XXXXXX"));
        QStringList published, addedFiles;
        QVector<Change> changes;
        const auto journal = QDir(runtime_paths::logDirectory()).filePath("library-import-" + QUuid::createUuid().toString(QUuid::Id128) + ".json");
        bool applied = false;
        QString error;
        const auto publish = [&]() -> bool {
            if (!stage.isValid()) return false;
            for (int i = 0; i < rows.size(); ++i) {
                if (canceled.load()) return false;
                auto row = rows[i].toObject();
                const auto sources = row.value("sources").toArray();
                const auto first = sources.first().toString();
                const bool direct = !QDir::isAbsolutePath(first) && first.count('/') == 1
                    && first.endsWith("/maidata.txt") && withinRoot(root, directory.filePath(first));
                if (initialSources.value(first) == sources || (direct && sources.size() == 1)) continue;
                const auto path = workingChart(root, row, canceled, true);
                QByteArray bytes;
                QString text;
                if (path.isEmpty() || !read(path, &bytes, nullptr) || !decode(bytes, &text, nullptr)) return false;
                const auto doc = SimaiDocument::fromText(text);
                const QDir staging(QDir(stage.path()).filePath(QString::number(i)));
                const QString chartName = row.value("handOrderArchive").toBool()
                    ? QString::fromLatin1(sticking::chartFileName) : QStringLiteral("maidata.txt");
                if (!QDir().mkdir(staging.path()) || !copySongFiles(path, staging, bytes, text, doc, chartName).isEmpty())
                    return false;
                QString folder = first.section('/', 0, 0);
                if (direct) {
                    const QDir target(directory.filePath(folder));
                    QDirIterator files(staging.path(), QDir::Files, QDirIterator::Subdirectories);
                    while (files.hasNext()) {
                        const auto staged = files.next();
                        const auto relative = staging.relativeFilePath(staged);
                        const auto output = target.filePath(relative);
                        if (relative == "maidata.txt") {
                            QByteArray original, merged;
                            if (!read(output, &original, nullptr) || !read(staged, &merged, nullptr)
                                || digest(original) != initialDigests.value(first)) return false;
                            changes.append({output, original, merged, {}});

                        } else if (!QFileInfo::exists(output)) {
                            if (!target.mkpath(QFileInfo(relative).path()) || !realDirectory(QFileInfo(output).absolutePath())
                                || !QFile::copy(staged, output)) return false;
                            addedFiles.append(output);
                        }
                    }
                } else {
                    const auto base = safeFolderName(doc.title) + " - " + row["id"].toString();
                    folder = base;
                    for (int suffix = 2; directory.exists(folder); ++suffix)
                        folder = base + " (" + QString::number(suffix) + ")";
                    if (!QDir().rename(staging.path(), directory.filePath(folder))) return false;
                    published.append(folder);
                }
                const QString chart = folder + QLatin1Char('/') + chartName;
                row["sources"] = QJsonArray{chart};
                if (!direct) row["ownedChart"] = chart;
                rows[i] = row;
            }
            if (!changes.isEmpty()) {
                applied = apply(root, &changes, journal, &error, [&](int) { return !canceled.load(); });
                if (!applied) return false;
            }
            return !canceled.load() && saveLibrarySettings(root, rows, initial);
        };
        if (!publish()) {
            if (applied && !undo(root, changes, journal, &error)) fail(error);
            for (const auto& file : addedFiles) QFile::remove(file);
            for (const auto& folder : published)
                if (!QDir().rename(directory.filePath(folder), QDir(stage.path()).filePath(QUuid::createUuid().toString())))
                    fail(directory.filePath(folder));
            fail(root);
            result.imported = result.merged = 0;
        }
    }
    if (progress)
        progress(100);
    return result;
}

QString safeFolderName(QString name)
{
    static const QRegularExpression invalid(R"([<>:"/\\|?*\x00-\x1f])");
    name = name.trimmed().replace(invalid, "_").left(140);
    while (name.endsWith('.') || name.endsWith(' '))
        name.chop(1);
    static const QRegularExpression reserved(
        R"(^(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$))", QRegularExpression::CaseInsensitiveOption);
    if (name.isEmpty() || reserved.match(name).hasMatch())
        name.prepend('_');
    return name;
}

QString exportLibrary(const QString& root, const QString& parent, const std::atomic_bool& canceled,
    const std::function<void(int)>& progress, QString* error)
{
    const QString name = safeFolderName(QDir(root).dirName());
    QDir dest(parent);
    auto fail = [&](const QString& path) {
        *error = qtTrId("library.export_failed").arg(path);
        return QString {};
    };
    const auto relative = QDir(root).relativeFilePath(dest.absolutePath());
    if (!realDirectory(parent) || insideLibrary(parent) || dest.exists(name)
        || !(relative == ".." || relative.startsWith("../") || QDir::isAbsolutePath(relative)))
        return fail(dest.filePath(name));
    QTemporaryDir stage(dest.filePath(".miacode-export-XXXXXX"));
    if (!stage.isValid())
        return fail(parent);
    const QDir output(stage.path());
    const auto byLevel = QStringLiteral("按难度查找"), byAuthor = QStringLiteral("按谱师查找");
    if (!output.mkdir(byLevel) || !output.mkdir(byAuthor))
        return fail(parent);
    int skipped = 0;
    const auto songs = librarySongs(root, &skipped, true, &canceled);
    if (skipped)
        return fail(root);
    QSet<QString> used;
    int done = 0;
    for (const auto& song : songs) {
        if (canceled.load())
            return fail(parent);
        QByteArray bytes;
        QString text;
        if (!read(song.path, &bytes, nullptr) || !decode(bytes, &text, nullptr))
            return fail(song.origin);
        if (!isBrowsableChart(root, song.path, text))
            continue;
        const auto doc = SimaiDocument::fromText(text);
        auto id = song.id;
        static const QRegularExpression digits("^[0-9]{1,6}$");
        if (!digits.match(id).hasMatch())
            id = numericId(doc, song.origin);
        if (id.isEmpty())
            id = QString::number(done + 1);
        const auto title = doc.title.trimmed().isEmpty() ? QFileInfo(song.path).dir().dirName() : doc.title;
        const auto folder = safeFolderName(title) + " - " + id;
        if (used.contains(folder.toCaseFolded()) || !output.mkdir(folder))
            return fail(folder);
        used.insert(folder.toCaseFolded());
        const QDir track(output.filePath(folder));
        const auto copyError = copySongFiles(song.path, track, bytes, text, doc);
        if (!copyError.isEmpty()) return fail(copyError);
        auto link = [&](const QString& group, const QString& value) {
            const auto category = group + "/" + safeFolderName(value);
            if (!output.mkpath(category))
                return false;
            const QString target = output.filePath(category + "/" + folder);
#ifdef Q_OS_WIN
            // Qt creates a native Shell link. Use the destination after publication.
            return QFile::link(QDir(dest.filePath(name)).filePath(folder), target + ".lnk");
#else
            return QFile::link("../../" + folder, target);
#endif
        };
        QSet<QString> authors, difficulties;
        for (int slot : doc.difficultyIds()) {
            const auto* d = doc.difficulty(slot);
            if (!d || d->chart.trimmed().isEmpty())
                continue;
            difficulties.insert(SimaiDocument::difficultyName(slot));
            const auto author = doc.effectiveDesignerForSlot(slot).trimmed();
            authors.insert(author.isEmpty() ? QStringLiteral("未署名") : author);
        }
        for (const auto& v : authors)
            if (!link(byAuthor, v))
                return fail(v);
        for (const auto& v : difficulties)
            if (!link(byLevel, v))
                return fail(v);
        ++done;
        if (progress)
            progress(100 * done / qMax(1, int(songs.size())));
    }
    if (canceled.load() || !dest.rename(stage.path(), dest.filePath(name)))
        return fail(dest.filePath(name));
    stage.setAutoRemove(false);
    return dest.filePath(name);
}
}
