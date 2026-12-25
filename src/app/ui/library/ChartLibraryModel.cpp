#include "app/ui/library/ChartLibraryModel.h"
#include "app/ui/document/DocumentModel.h"
#include "app/services/UiRequestService.h"
#include "common/RuntimePaths.h"
#include "core/chart/document/SimaiDocument.h"
#include "app/services/ManagedChartLibrary.h"
#include "core/chart/document/AdvancedMetadata.h"
#include <QRegularExpression>
#include "core/chart/ChartAssetPaths.h"
#include "core/chart/ChartVersion.h"
#include "core/chart/document/ChartClockCount.h"
#include <QCollator>
#include <QDateTime>
#include <QGuiApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTextCursor>
#include <QUuid>
#include <algorithm>
#include <utility>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <shlwapi.h>
#endif

namespace miacode::ui {
namespace {
// Reserve room for the detail pane, current editor and up to five open buffers.
constexpr int activeWatchSlots = 7;

QStringList missingWatches(QFileSystemWatcher& watcher, QSet<QString> desired)
{
    QStringList obsolete;
    for (const auto& path : watcher.directories() + watcher.files())
        if (!desired.remove(path)) obsolete.append(path);
    if (!obsolete.isEmpty()) watcher.removePaths(obsolete);
    return desired.values();
}

bool saveJson(const QString& path,const QJsonObject& value,QString* error=nullptr)
{
    if(!QDir().mkpath(QFileInfo(path).absolutePath())) {
        if(error)*error=QStringLiteral("Cannot create recovery directory: %1").arg(path);
        return false;
    }
    QSaveFile file(path); file.setDirectWriteFallback(false);
    const auto bytes=QJsonDocument(value).toJson(QJsonDocument::Compact);
    if (file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size() && file.commit()) return true;
    if(error)*error=file.errorString();
    return false;
}
QJsonObject loadJson(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size()>128*1024*1024) return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}
QString storageDirectory(const char* name)
{
    QDir directory(QFileInfo(miacode::runtime_paths::configFile("preferences_v2.json")).absolutePath());
    directory.cdUp();
    return directory.filePath(QString::fromLatin1(name));
}
QString recoveryPath() { return QDir(storageDirectory("sessions")).filePath("chart-library.json"); }

double positiveNumber(const QString& raw)
{
    const double value = raw.trimmed().toDouble();
    return qIsFinite(value) && value > 0.0 ? value : 0.0;
}

double sortConstant(const QString& label)
{
    static const QRegularExpression pattern(QStringLiteral(R"(^(\d+(?:\.\d+)?)([+?]?)$)"));
    const auto match = pattern.match(label.trimmed());
    if (!match.hasMatch()) return 0.0;
    return positiveNumber(match.captured(1)) + (match.captured(2) == "+" ? 0.6 : 0.0);
}

int logicalCompare(const QString& a, const QString& b)
{
#ifdef Q_OS_WIN
    return StrCmpLogicalW(reinterpret_cast<const wchar_t*>(a.utf16()), reinterpret_cast<const wchar_t*>(b.utf16()));
#else
    static const auto collator = [] {
        QCollator numeric;
        numeric.setCaseSensitivity(Qt::CaseInsensitive);
        numeric.setNumericMode(true);
        return numeric;
    }();
    return collator.compare(a, b);
#endif
}
}
LibraryDocument::LibraryDocument(QString path,QByteArray bytes,QObject* parent)
    : QObject(parent),original(std::move(bytes)),expectedHash(library::digest(original)),path_(std::move(path))
{
    QString value; library::decode(original,&value,nullptr);
    document_.setPlainText(value); savedText_=value; document_.setUndoRedoEnabled(true);
    connect(&document_,&QTextDocument::contentsChanged,this,[this]{++revision_; emit changed();});
}
void LibraryDocument::setText(const QString& value) { replaceText(value); }
bool LibraryDocument::replaceText(const QString& value)
{
    if (value.toUtf8().size()>library::kMaximumFileBytes) {
        error_=qtTrId("library.file_limit");emit changed();return false;
    }
    if (!error_.isEmpty()) {error_.clear();emit changed();}
    if (value==text()) return true;
    historyBytes_+=document_.characterCount()*2;
    if (historyBytes_>8*1024*1024) { document_.clearUndoRedoStacks(); historyBytes_=0; }
    QTextCursor cursor(&document_); cursor.beginEditBlock(); cursor.select(QTextCursor::Document);
    cursor.insertText(value); cursor.endEditBlock();
    return true;
}
void LibraryDocument::markSaved(QByteArray bytes)
{ original=std::move(bytes); expectedHash=library::digest(original); savedText_=text(); emit changed(); }

ChartLibraryModel::ChartLibraryModel(miacode::UiRequestService& requests,DocumentModel& document,QObject* parent)
    : QAbstractListModel(parent),requests_(&requests),document_(&document)
{
    watchTimer_.setSingleShot(true);
    connect(&watchTimer_, &QTimer::timeout, this, &ChartLibraryModel::addPendingWatches);
    refreshTimer_.setSingleShot(true); refreshTimer_.setInterval(800);
    recoveryTimer_.setSingleShot(true); recoveryTimer_.setInterval(500);
    connect(&refreshTimer_, &QTimer::timeout, this, [this] {
        if (busy_) refreshTimer_.start();
        else refresh();
    });
    connect(&recoveryTimer_,&QTimer::timeout,this,&ChartLibraryModel::saveRecovery);
    connect(&document, &DocumentModel::documentSaved, this, &ChartLibraryModel::queueSavedChart);
    for (auto* watcher : {&watcher_, &activeWatcher_}) {
        connect(watcher, &QFileSystemWatcher::directoryChanged, this, [this] { refreshTimer_.start(); });
        connect(watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString& path) {
            pendingSavedCharts_.insert(path);
            refreshTimer_.start();
        });
    }
    connect(&document, &DocumentModel::currentFilePathChanged, this, &ChartLibraryModel::updateActiveWatches);
    connect(&progress_, &JobProgressService::cancellationRequested, this, [this](quint64 token) { if(token==progress_.token())cancel(); });
    connect(&document, &DocumentModel::currentFilePathChanged, this, &ChartLibraryModel::currentChartChanged);
    connect(&document, &DocumentModel::metadataChanged, this, &ChartLibraryModel::currentChartChanged);
    restoreRecovery();
}
ChartLibraryModel::~ChartLibraryModel()
{ cancel(); if(worker_) { worker_->wait(); delete worker_; } saveRecovery(); }
int ChartLibraryModel::rowCount(const QModelIndex& parent) const { return parent.isValid()?0:visible_.size(); }
QVariant ChartLibraryModel::data(const QModelIndex& index,int role) const
{
    if(!index.isValid() || index.row()<0 || index.row()>=visible_.size())return {};
    const int mapped=visible_[index.row()];
    if(mapped<0||mapped>=entries_.size())return {};
    const auto& e=entries_[mapped];
    switch(role) {
    case JacketRole: {
        const auto file = chart_assets::resolveBackgroundMediaPath(e.path, false);
        return !file.isEmpty() ? QUrl::fromLocalFile(file) : QUrl{};
    }
    case BadgesRole: {
        QVariantList badges;
        const auto levels = e.levels.split(" / ", Qt::SkipEmptyParts);
        for (const auto& level : levels) {
            const auto code = level.section(' ', 0, 0);
            for (int slot = 1; slot <= 7; ++slot) {
                if (SimaiDocument::difficultyShortName(slot) == code) {
                    badges.append(QVariantMap{{"slot", slot}, {"name", code}, {"label", level.section(' ', 1)}});
                    break;
                }
            }
        }
        return badges;
    }
    case PackRole:return e.pack; case GenreRole:return e.genre; case SongIdRole:return e.songId; case KindRole:return e.kind;
    case PathRole:return e.path; case TitleRole:return e.title; case ArtistRole:return e.artist;
    case LevelsRole:return e.levels; case VersionRole:return e.version; case DigestRole:return e.hash;
    case DuplicateRole:return e.copies; case SelectedRole:return selected_.contains(e.path); default:return {};
    }
}
QHash<int,QByteArray> ChartLibraryModel::roleNames() const
{ return {{PathRole,"chartPath"},{TitleRole,"chartTitle"},{ArtistRole,"artist"},{LevelsRole,"levels"},
    {JacketRole,"jacketUrl"},{BadgesRole,"difficultyBadges"},{PackRole,"chartPack"},{GenreRole,"chartGenre"},{SongIdRole,"songId"},{KindRole,"chartKind"},
    {VersionRole,"chartVersion"},{DigestRole,"sha256"},{DuplicateRole,"copies"},{SelectedRole,"selected"}}; }
void ChartLibraryModel::Entry::updateSearch()
{
    search = QStringList{path, title, artist, levels, version, pack, genre, songId, kind, versionCategory, highestDesigner}.join(' ').toCaseFolded();
}

QStringList ChartLibraryModel::genreSuggestions() const
{
    auto names = metadata::genreNames();
    names.append(genres_);
    names.removeDuplicates();
    return names;
}

QStringList ChartLibraryModel::versionSuggestions() const
{
    auto names = chart_version::officialNames();
    QStringList custom;
    for (const auto& entry : entries_) {
        if (!entry.version.isEmpty() && entry.officialVersion == 0) custom.append(entry.version);
    }
    custom.removeDuplicates();
    std::sort(custom.begin(), custom.end(), [](const auto& a, const auto& b) { return logicalCompare(a, b) < 0; });
    names.append(custom);
    return names;
}

QStringList ChartLibraryModel::versionCategorySuggestions() const
{
    return versions_;
}

void ChartLibraryModel::setSortColumn(int column)
{
    if (column < SortTitle || column > SortDesigner || sortColumn_ == column) return;
    sortColumn_ = column;
    rebuildFilter();
}

void ChartLibraryModel::setSortDescending(bool descending)
{
    if (sortDescending_ == descending) return;
    sortDescending_ = descending;
    rebuildFilter();
}

void ChartLibraryModel::setPack(const QString& value)
{
    if (pack_ != value) { pack_ = value; rebuildFilter(); }
}

void ChartLibraryModel::setDifficultyMask(int mask)
{
    mask &= 0xfe; // Simai difficulty IDs range from 1 (Easy) to 7 (Utage).
    if (mask == difficultyMask_) return;
    difficultyMask_ = mask;
    rebuildFilter();
}

int ChartLibraryModel::firstMatchingDifficulty(const Entry& entry) const
{
    const int matching = entry.difficultyMask & difficultyMask_;
    for (int slot = 1; slot <= 7; ++slot)
        if (matching & (1 << slot)) return slot;
    return 0;
}

void ChartLibraryModel::setGenre(const QString& value)
{
    if (genre_ != value) { genre_ = value; rebuildFilter(); }
}

void ChartLibraryModel::setVersionCategory(const QString& value)
{
    if (versionCategory_ != value) { versionCategory_ = value; rebuildFilter(); }
}

void ChartLibraryModel::rebuildFilter(QVector<Entry>* replacement)
{
    const auto matches = [none = uncategorized()](const QString& filter, const QString& field) {
        return filter.isEmpty() || (filter == none ? field.isEmpty() : filter == field);
    };
    beginResetModel();
    if (replacement) {
        entries_.swap(*replacement);
        QSet<QString> packs = indexedPacks_;
        QSet<QString> genres, versions;
        for (const auto& name : catalogNames("genre")) genres.insert(name);
        for (const auto& name : catalogNames("miacode_version_category")) versions.insert(name);
        for (const auto& entry : entries_) {
            if (!entry.pack.isEmpty()) packs.insert(entry.pack);
            if (!entry.versionCategory.isEmpty()) versions.insert(entry.versionCategory);
            if (!entry.genre.isEmpty()) genres.insert(entry.genre);
        }
        packs_ = packs.values(); packs_.sort();
        genres_ = genres.values(); genres_.sort();
        versions_ = versions.values(); versions_.sort();
        if (!packs.contains(pack_)) pack_.clear();
        if (genre_ != uncategorized() && !genres.contains(genre_)) genre_.clear();
        if (versionCategory_ != uncategorized() && !versions.contains(versionCategory_)) versionCategory_.clear();
    }
    visible_.clear();
    const auto words=query_.toCaseFolded().split(QLatin1Char(' '),Qt::SkipEmptyParts);
    for(int i=0;i<entries_.size();++i) {
        const auto& e=entries_[i]; bool keep=!duplicatesOnly_ || e.copies>1;
        keep = keep && (pack_.isEmpty() || e.pack == pack_) && matches(genre_, e.genre)
            && matches(versionCategory_, e.versionCategory)
            && (!difficultyMask_ || (e.difficultyMask & difficultyMask_));
        for(const auto& word:words) keep=keep&&e.search.contains(word);
        if(keep)visible_.append(i);
    }
    const auto compareNumber = [](auto a, auto b) { return (a > b) - (a < b); };
    const auto compareSong = [this, compareNumber](int left, int right) {
        const auto& a = entries_[left];
        const auto& b = entries_[right];
        int compare = 0;
        switch (sortColumn_) {
        case SortArtist: compare = logicalCompare(a.artist, b.artist); break;
        case SortBpm: compare = compareNumber(a.bpm, b.bpm); break;
        case SortVersion:
            if (a.version.isEmpty() != b.version.isEmpty()) return !a.version.isEmpty();
            if ((a.officialVersion != 0) != (b.officialVersion != 0))
                return sortDescending_ ? a.officialVersion == 0 : a.officialVersion != 0;
            compare = a.officialVersion ? compareNumber(a.officialVersion, b.officialVersion)
                                        : logicalCompare(a.version, b.version);
            break;
        case SortGenre: compare = logicalCompare(a.genre, b.genre); break;
        case SortConstant: compare = compareNumber(a.highestConstant, b.highestConstant); break;
        case SortDesigner: compare = logicalCompare(a.highestDesigner, b.highestDesigner); break;
        default: break;
        }
        if (compare == 0) compare = logicalCompare(a.title, b.title);
        if (compare == 0) compare = a.path.compare(b.path);
        return sortDescending_ ? compare > 0 : compare < 0;
    };
    std::sort(visible_.begin(), visible_.end(), compareSong);
    endResetModel(); emit changed();
}
void ChartLibraryModel::setQuery(const QString& value) {if(query_!=value){query_=value;rebuildFilter();}}
void ChartLibraryModel::setDuplicatesOnly(bool value){if(duplicatesOnly_!=value){duplicatesOnly_=value;rebuildFilter();}}
QString ChartLibraryModel::journalPath() const
{return QDir(storageDirectory("logs")).filePath("library-"+QUuid::createUuid().toString(QUuid::Id128)+".json");}
void ChartLibraryModel::chooseRoot()
{
    if(busy_)return;
    miacode::FileRequest request;request.selectFolder=true;request.title=qtTrId("library.choose_root");request.startPath=root_;
    if (root_.isEmpty() && !currentChartPath().isEmpty()) {
        auto parent = QFileInfo(currentChartPath()).absoluteDir();
        parent.cdUp();
        request.startPath = parent.absolutePath();
    }
    QPointer<ChartLibraryModel> guard(this);
    requests_->requestFile(request,[guard](const QString& path){if(guard&&!path.isEmpty())guard->setRoot(path);});
}
void ChartLibraryModel::reportProgress(int percent)
{
    QMetaObject::invokeMethod(this,[this,percent]{progress_.report(percent,status_);},Qt::QueuedConnection);
}

void ChartLibraryModel::chooseExport()
{
    if (busy_ || root_.isEmpty()) return;
    FileRequest request;
    request.selectFolder=true; request.title=qtTrId("library.export");
    QPointer<ChartLibraryModel> guard(this);
    requests_->requestFile(request,[guard,root=root_](const QString& parent){
        if (!guard || guard->busy_ || parent.isEmpty() || guard->root_!=root) return;
        guard->busy_=true; guard->status_=qtTrId("library.export");
        guard->progress_.begin(localizedText("library.title"),localizedText("library.export"),true);
        guard->cancel_=std::make_shared<std::atomic_bool>(false);
        emit guard->changed();
        guard->worker_=QThread::create([guard,root,parent,canceled=guard->cancel_]{
            QString error;
            const auto path=library::exportLibrary(root,parent,*canceled,[guard](int p){guard->reportProgress(p);},&error);
            QMetaObject::invokeMethod(guard,[guard,path,error]{
                guard->status_=error.isEmpty()?qtTrId("library.export_done").arg(path):error;
                guard->finishThread();
            },Qt::QueuedConnection);
        });
        guard->worker_->start();
    });
}

bool ChartLibraryModel::writeChartChanges(QVector<library::Change>* changes,QString* error)
{
    QSet<QString> allowed;
    const auto catalog = root_.isEmpty() ? QString{} : library::libraryCategoryFile(root_);
    for (auto& change:*changes) {
        if (change.currentChart || change.path == catalog) {
            allowed.insert(change.path);
            continue;
        }
        const auto* entry=entryFor(change.path);
        const auto path=entry ? library::editableChartPath(root_,change.path,entry->record) : QString{};
        if (path.isEmpty()) { *error=qtTrId("library.conflict"); return false; }
        change.path=path; allowed.insert(path);
    }
    return library::apply(root_,changes,journalPath(),error,{},allowed);
}
QString ChartLibraryModel::collectionName() const
{
    if (root_.isEmpty()) return {};
    return QDir(root_).dirName();
}

void ChartLibraryModel::pickImportSources(bool archives)
{
    if (busy_ || root_.isEmpty() || pickingImportSources_) return;
    FileRequest request;
    request.selectFolder = !archives;
    if (archives) request.nameFilters = {QStringLiteral("ZIP (*.zip)")};
    request.title = archives ? qtTrId("library.choose_zip") : qtTrId("library.choose_folders");
    const QString root = root_;
    const auto generation = ++importPickerGeneration_;
    pickingImportSources_ = true;
    emit changed();
    QPointer<ChartLibraryModel> guard(this);
    requests_->requestFiles(request, [guard, root, generation](const QStringList& paths) {
        if (!guard || guard->root_ != root || guard->importPickerGeneration_ != generation) return;
        guard->pickingImportSources_ = false;
        for (const auto& path : paths)
            if (!guard->importPaths_.contains(path))
                guard->importPaths_.append(path);
        emit guard->changed();
    });
}

void ChartLibraryModel::clearImportSources()
{
    ++importPickerGeneration_;
    importPaths_.clear();
    pickingImportSources_ = false;
    emit changed();
}

void ChartLibraryModel::startBatchImport()
{
    if (busy_ || pickingImportSources_ || importPaths_.isEmpty()) return;
    importFolders(std::exchange(importPaths_, QStringList{}), pack_);
}

void ChartLibraryModel::importFolders(const QStringList& folders, const QString& targetPack)
{
    runImport(folders, targetPack, false);
}

void ChartLibraryModel::consolidateSongs()
{
    runImport({}, {}, true);
}

void ChartLibraryModel::runImport(const QStringList& folders, const QString& targetPack, bool consolidate)
{
    if (busy_ || (!consolidate && folders.isEmpty()) || !library::isManagedLibrary(root_)) return;
    busy_ = true;
    importInProgress_ = true;
    status_ = qtTrId("library.importing");
    emit changed();
    progress_.begin(localizedText("library.title"), localizedText("library.importing"), true);
    progress_.report(0,localizedText("library.importing"));
    cancel_ = std::make_shared<std::atomic_bool>(false);
    QSet<QString> protectedPaths;
    for (const auto* session : sessions_) protectedPaths.insert(session->path());
    if (document_) for (const auto& path : document_->openSongPaths()) protectedPaths.insert(QFileInfo(path).canonicalFilePath());
    worker_ = QThread::create([this, root = root_, folders, targetPack, consolidate, protectedPaths, canceled = cancel_] {
        const auto result = library::importChartFolders(root, folders, *canceled, targetPack, protectedPaths, consolidate,
            [this](int percent) { reportProgress(percent); });
        QMetaObject::invokeMethod(this, [this, result, canceled] {
            importInProgress_ = false;
            finishThread();
            refreshTimer_.stop();
            importStatus_ = qtTrId("library.batch_import_summary")
                .arg(result.imported).arg(result.merged).arg(result.existing).arg(result.conflicts).arg(result.failed);
            if (canceled->load()) importStatus_.prepend(qtTrId("library.import_stopped") + " ");
            if (!result.firstError.isEmpty()) importStatus_ += " (" + result.firstError + ")";
            refresh();
        }, Qt::QueuedConnection);
    });
    worker_->start();
}

void ChartLibraryModel::clearLibraryIndex()
{
    refreshTimer_.stop();
    watchTimer_.stop();
    pendingWatches_.clear();
    missingWatches(watcher_, {});
    missingWatches(activeWatcher_, {});
    libraryIndex_ = {};
    reusedCharts_ = 0;
    detailPath_.clear();
    restoringSessions_ = false;
}

void ChartLibraryModel::updateActiveWatches()
{
    QSet<QString> desired;
    const auto watch = [&](const QString& path) {
        if (!libraryIndex_.sourceByPath.contains(path)) return;
        desired.insert(path);
        desired.insert(QFileInfo(path).absolutePath());
    };
    watch(detailPath_);
    if (document_) watch(document_->currentFilePath());
    for (const auto* session : sessions_) watch(session->path());
    const auto missing = missingWatches(activeWatcher_, std::move(desired));
    if (!missing.isEmpty()) activeWatcher_.addPaths(missing);
}

void ChartLibraryModel::addPendingWatches()
{
    // Native watch creation can block on filesystem I/O. Yield between batches.
    constexpr int batchSize = 48;
    if (pendingWatches_.isEmpty()) return;
    const auto batch = pendingWatches_.mid(0, batchSize);
    pendingWatches_.remove(0, batch.size());
    watcher_.addPaths(batch);
    if (!pendingWatches_.isEmpty()) watchTimer_.start(0);
}

bool ChartLibraryModel::setRoot(const QString& path)
{
    if(busy_)return false;
    const QFileInfo dir(path);
    if (!library::isManagedLibrary(path)) { status_=qtTrId("library.invalid_root");emit changed();return false; }
    const QString canonical=dir.canonicalFilePath();
    if(canonical.isEmpty())return false;
    if(root_!=canonical && !sessions_.isEmpty()){status_=qtTrId("library.close_sessions_first");emit changed();return false;}
    if(root_!=canonical && !unavailableRecovery_.isEmpty()) {
        const QString archive=QDir(storageDirectory("sessions")).filePath("library-unavailable-"+QUuid::createUuid().toString(QUuid::Id128)+".json");
        QString error;
        if(!saveJson(archive,{{"schema",1},{"root",root_.isEmpty()?deferredRoot_:root_},{"sessions",unavailableRecovery_}},&error)) {
            status_=qtTrId("library.recovery_failed").arg(error);emit changed();return false;
        }
        unavailableRecovery_={}; deferredRoot_.clear();
        requests_->postNotice(NoticeSeverity::Information,qtTrId("library.title"),qtTrId("library.recovery_archived").arg(archive));
    }
    if (root_ == canonical) {
        refresh();
        return true;
    }
    clearLibraryIndex();
    difficultyMask_ = 0;
    pack_.clear(); genre_.clear(); versionCategory_.clear(); importStatus_.clear();
    indexedPacks_.clear(); pendingSavedCharts_.clear(); clearImportSources();
    root_=canonical;selected_.clear();selectionAnchor_.clear();prepared_.clear();undo_.clear();QVector<Entry> restored;
    rebuildFilter(&restored); refresh(); return true;
}
void ChartLibraryModel::finishThread()
{ if(worker_){worker_->wait();delete worker_;worker_=nullptr;}progress_.end();busy_=false;emit changed(); }
void ChartLibraryModel::cancel(){if(cancel_)cancel_->store(true);}

void ChartLibraryModel::queueSavedChart(const QString& path)
{
    if (root_.isEmpty() || !library::withinRoot(root_, path)) return;
    pendingSavedCharts_.insert(QFileInfo(path).canonicalFilePath());
    refreshTimer_.start();
}

void ChartLibraryModel::refresh()
{
    if(busy_||root_.isEmpty())return;
    if(!library::isManagedLibrary(root_)){status_=qtTrId("library.recovery_unavailable");emit changed();return;}
    refreshTimer_.stop();
    const auto root = root_;
    const auto generation = ++generation_;
    cancel_ = std::make_shared<std::atomic_bool>(false);
    busy_ = true;
    status_ = qtTrId("library.scanning");
    emit changed();
    progress_.begin(localizedText("library.title"), localizedText("library.scanning"), true);
    progress_.reportIndeterminate(localizedText("library.scanning"));
    const auto savedCharts = std::exchange(pendingSavedCharts_, QSet<QString>{});
    worker_ = QThread::create([this, root, generation, canceled = cancel_, previous = entries_, savedCharts] {
        QVector<Entry> found;
        QHash<QString, int> hashes;
        int skipped = 0;
        qint64 indexBytes = 0;
        QHash<QString, const Entry*> cached;
        cached.reserve(previous.size());
        for (const auto& entry : previous) {
            if (canceled->load()) break;
            if (!savedCharts.contains(entry.path)) cached.insert(entry.path, &entry);
        }
        library::LibraryIndex scan;
        QSet<QString> packs;
        const auto rows = library::librarySongs(root, &skipped, false, canceled.get(),
            [this](int percent) { if (percent % 5 == 0) reportProgress(percent / 5); }, &packs, &scan);
        int done = 0, last = -1, reused = 0;
        for (const auto& row : rows) {
            if (canceled->load()) break;
            const int percent = 20 + int(80LL * done++ / rows.size());
            if (percent != last) {
                last = percent;
                reportProgress(percent);
            }
            const auto path = row.path;
            const QFileInfo info(path);
            if (found.size()>=100000) {++skipped;break;}
            const auto* prior = cached.value(path);
            Entry e;
            if (prior && prior->size == info.size() && prior->modified == info.lastModified().toMSecsSinceEpoch()
                && prior->record.value("id") == row.record.value("id")) {
                e = *prior;
                ++reused;
            } else {
                QByteArray bytes;QString text,error;
                if (!library::read(path, &bytes, &error) || !library::decode(bytes, &text, &error)) { ++skipped; continue; }
                if (!library::isBrowsableChart(root, path, text)) {
                    ++skipped;
                    continue;
                }
                const auto doc=SimaiDocument::fromText(text);QStringList levels;
                for(int id:doc.difficultyIds())if(const auto* d=doc.difficulty(id))levels.append(SimaiDocument::difficultyShortName(id)+" "+d->level);
                const QString version = metadata::fieldValue(doc, "version").trimmed();
                e={path,doc.title.left(512),doc.artist.left(512),levels.join(" / ").left(256),version.left(256),QString::fromLatin1(library::digest(bytes).toHex()),{},info.size(),info.lastModified().toMSecsSinceEpoch(),1};
                e.versionCategory = metadata::fieldValue(doc, "miacode_version_category").trimmed().left(256);
                e.genre = metadata::fieldValue(doc, "genre").trimmed().left(256);
                if (const auto knownVersion = chart_version::namedVersion(version))
                    e.officialVersion = knownVersion->officialSortKey();
                e.bpm = chart_clock::wholeBpmFromFields(doc.extraFields);
                int highestSlot = 0;
                for (const int slot : doc.difficultyIds()) {
                    const auto& difficulty = *doc.difficulty(slot);
                    e.difficultyMask |= 1 << slot;
                    if (difficulty.chart.trimmed().isEmpty()) continue;
                    if (e.bpm == 0.0) e.bpm = chart_clock::firstBpmFromChart(difficulty.chart);
                    const double constant = positiveNumber(metadata::fieldValue(doc, "level_constant_" + QString::number(slot)));
                    const double rating = constant > 0.0 ? constant : sortConstant(difficulty.level);
                    if (rating >= e.highestConstant) {
                        highestSlot = slot;
                        e.highestConstant = rating;
                    }
                }
                e.highestDesigner = doc.effectiveDesignerForSlot(highestSlot).trimmed().left(512);
                e.songId = metadata::fieldValue(doc, "shortid").trimmed();
                {
                    const QString original=row.origin;
                    if (e.title.isEmpty()) e.title = QFileInfo(original).dir().dirName().left(512);
                    if (e.songId.isEmpty()) {
                        // Recognized archive and game folder layouts, never an arbitrary numeric parent.
                        e.songId = library::catalogIdFromPath(original);
                    }
                }
                const auto cabinet = metadata::fieldValue(doc, "cabinet").trimmed().toUpper();
                bool knownId = false;
                int id = e.songId.toInt(&knownId);
                knownId = knownId && id >= 0 && id <= 999999;
                const bool banquet = library::hasUtageMetadata(e.title, e.genre)
                    || (knownId && id >= 100000 && id < 200000);
                if (banquet) e.kind = "UTAGE";
                else if ((knownId && id >= 10000 && id < 20000) || cabinet == "DX"
                         || e.title.endsWith("[DX]", Qt::CaseInsensitive)) e.kind = "DX";
                else if (cabinet == "SD" || e.title.endsWith("[SD]", Qt::CaseInsensitive)
                         || (knownId && id < 10000)) e.kind = "SD";
                if (knownId) {
                    if (banquet && id < 20000) id += 100000;
                    else if (e.kind == "DX" && id < 10000) id += 10000;
                    e.songId = QString::number(id);
                } else e.songId.clear();
                if (!row.id.isEmpty()) e.songId = row.id;
            }
            e.record = row.record;
            if (e.search.isEmpty() || e.pack != row.pack) {
                e.pack = row.pack;
                e.updateSearch();
            }
            indexBytes += 2 * (e.path.size()+e.title.size()+e.artist.size()+e.levels.size()+e.version.size()+e.hash.size()+e.search.size()) + 128;
            if(indexBytes>64*1024*1024){++skipped;break;}
            ++hashes[e.hash];found.append(e);
        }
        QSet<QString> watches;
        if (!canceled->load()) {
            for (auto& e : found) e.copies = hashes.value(e.hash);
            std::sort(found.begin(), found.end(), [](const Entry& a, const Entry& b) {
                if (a.pack != b.pack) return a.pack < b.pack;
                if (a.songId.isEmpty() != b.songId.isEmpty()) return !a.songId.isEmpty();
                if (a.songId != b.songId) return a.songId.toInt() < b.songId.toInt();
                if (a.title != b.title) return a.title < b.title;
                return a.path < b.path;
            });
            for (const auto& path : scan.watchDirectories) {
                if (watches.size() >= library::maxWatchDirectories - activeWatchSlots) break;
                watches.insert(path);
            }
            for (const auto& row : rows) {
                if (watches.size() >= library::maxWatchDirectories - activeWatchSlots) break;
                const auto zip = row.origin.indexOf(".zip!/", 0, Qt::CaseInsensitive);
                watches.insert(QFileInfo(zip < 0 ? row.origin : row.origin.left(zip + 4)).absolutePath());
            }
            const auto directoryCount = watches.size();
            for (const auto& path : {library::librarySettingsFile(root), QDir(root).filePath(".better-library.json")})
                if (QFileInfo::exists(path)) watches.insert(path);
            for (const auto& entry : found) {
                if (watches.size() - directoryCount >= library::maxWatchFiles - activeWatchSlots) break;
                watches.insert(entry.path);
            }
        }
        QMetaObject::invokeMethod(this, [this, generation, canceled, found = std::move(found), savedCharts,
            watches = std::move(watches), scan = std::move(scan), packs = std::move(packs), skipped, reused]() mutable {
            if (generation != generation_) return;
            if (canceled->load()) {
                pendingSavedCharts_.unite(savedCharts);
                refreshTimer_.stop();
                status_ = qtTrId("library.canceled");
                finishThread();
                return;
            }
            QSet<QString> existing;
            for (const auto& e : found) existing.insert(e.path);
            indexedPacks_ = std::move(packs);
            libraryIndex_ = std::move(scan);
            reusedCharts_ = reused;
            selected_.intersect(existing);
            rebuildFilter(&found);
            watchTimer_.stop();
            pendingWatches_ = missingWatches(watcher_, std::move(watches));
            if (pendingWatches_.removeOne(root_)) pendingWatches_.prepend(root_);
            addPendingWatches();
            updateActiveWatches();
            recoveryTimer_.start();
            status_=importStatus_.isEmpty() ? qtTrId("library.indexed").arg(entries_.size()).arg(skipped) : importStatus_;
            importStatus_.clear();
            if (restoringSessions_) restoreIndexedSessions();
            finishThread();
        },Qt::QueuedConnection);
    });worker_->start();
}
void ChartLibraryModel::selectPath(const QString& path,bool value)
{
    if (busy_ || rowForPath(path) < 0) return;
    selectionAnchor_ = path;
    if (value) selected_.insert(path);
    else selected_.remove(path);
    selectionChanged();
}

bool ChartLibraryModel::shiftSelectionHeld() const
{
    return QGuiApplication::keyboardModifiers().testFlag(Qt::ShiftModifier);
}

void ChartLibraryModel::toggleBatchRow(const QString& path, bool extend)
{
    selectSongRow(path, true, extend);
}

void ChartLibraryModel::selectionChanged()
{
    prepared_.clear();
    if (rowCount()) emit dataChanged(index(0), index(rowCount() - 1), {SelectedRole});
    emit changed();
}

void ChartLibraryModel::selectVisible(bool value)
{
    if (busy_) return;
    for (int i : visible_) {
        if (value) selected_.insert(entries_[i].path);
        else selected_.remove(entries_[i].path);
    }
    selectionAnchor_.clear();
    selectionChanged();
}
QString ChartLibraryModel::chartCaption(const QString& path) const
{
    for (const auto& entry : entries_) {
        if (entry.path != path) continue;
        QStringList parts{entry.title.isEmpty() ? qtTrId("library.untitled") : entry.title};
        const bool banquet = entry.kind == "UTAGE";
        const QString tag = banquet ? library::utageSuffix : QStringLiteral("[%1]").arg(entry.kind);
        if (!entry.kind.isEmpty() && !entry.title.endsWith(tag, Qt::CaseInsensitive))
            parts << (banquet ? qtTrId("library.utage") : entry.kind);
        if (!entry.songId.isEmpty()) parts << entry.songId;
        return parts.join(QStringLiteral(" · "));
    }
    return QDir(root_).relativeFilePath(path);
}

QVariantList ChartLibraryModel::sessions()const{QVariantList result;for(auto* s:sessions_)result.append(QVariant::fromValue(static_cast<QObject*>(s)));return result;}
void ChartLibraryModel::openBuffer(const QString& path)
{
    if (importInProgress_) return;
    for(auto* s:sessions_)if(s->path()==path){formDrafts_.remove(s);active_=s;emit changed();return;}
    if(sessions_.size()>=5){status_=qtTrId("library.session_limit");emit changed();return;}
    QByteArray bytes;QString text,error;
    if(!entryFor(path)||!library::read(path,&bytes,&error)||!library::decode(bytes,&text,&error)){
        status_=error.isEmpty()?qtTrId("library.invalid_root"):error;emit changed();return;
    }
    auto* session=new LibraryDocument(path,bytes,this);sessions_.append(session);active_=session;
    connect(session,&LibraryDocument::changed,this,[this]{recoveryTimer_.start();});
    updateActiveWatches();
    recoveryTimer_.start();emit changed();
}
void ChartLibraryModel::activateBuffer(int index){if(index>=0&&index<sessions_.size()){active_=sessions_[index];emit changed();}}
void ChartLibraryModel::closeActive()
{
    QPointer<LibraryDocument> session=active_;if(!session)return;
    const auto close=[this,session](bool yes){if(!session||!yes)return;formDrafts_.remove(session);sessions_.removeAll(session);if(active_==session)active_=sessions_.isEmpty()?nullptr:sessions_.first();delete session;updateActiveWatches();saveRecovery();emit changed();};
    if(session->dirty()) requests_->requestConfirmation(qtTrId("library.close_buffer"),qtTrId("library.discard_prompt"),qtTrId("library.discard"),close);
    else close(true);
}
bool ChartLibraryModel::pathOpen(const QString& path) const
{
    if (bufferFor(path)) return true;
    if (document_) {
        for (const auto& open : document_->openSongPaths())
            if (QFileInfo(open) == QFileInfo(path)) return true;
    }
    return false;
}
bool ChartLibraryModel::protectedChanges(const QVector<library::Change>& changes)const
{for(const auto&c:changes)if(pathOpen(c.path))return true;return false;}
void ChartLibraryModel::requestSave(LibraryDocument* session)
{
    if(!session||!session->dirty()||busy_)return;
    if(document_ && document_->openSongPaths().contains(session->path())){
        status_=qtTrId("library.close_editor_first");emit changed();return;
    }
    QByteArray bytes;QString error;
    if(!library::read(session->path(),&bytes,&error)||library::digest(bytes)!=session->expectedHash){status_=qtTrId("library.conflict");emit changed();return;}
    QVector<library::Change> change{{session->path(),bytes,library::encode(session->text(),session->original),{}}};
    if(writeChartChanges(&change,&error)){session->markSaved(change.first().after);status_=qtTrId("library.saved");saveRecovery();refresh();}
    else status_=error;
    emit changed();
}
void ChartLibraryModel::saveActive(){requestSave(active_);}
void ChartLibraryModel::selectSongRow(const QString& path, bool toggle, bool extend)
{
    const int row = rowForPath(path);
    if (busy_ || row < 0) return;
    const int anchor = extend ? rowForPath(selectionAnchor_) : -1;
    if (!toggle) selected_.clear();
    if (anchor >= 0) {
        for (int i = qMin(anchor, row); i <= qMax(anchor, row); ++i)
            selected_.insert(pathAt(i));
    } else {
        selectionAnchor_ = path;
        if (toggle && selected_.contains(path)) selected_.remove(path);
        else selected_.insert(path);
    }
    selectionChanged();
}

bool ChartLibraryModel::controlSelectionHeld() const
{
    return QGuiApplication::keyboardModifiers().testFlag(Qt::ControlModifier);
}
void ChartLibraryModel::openInEditor(const QString& path, int difficulty)
{
    const auto* entry = entryFor(path);
    if (!document_ || !entry || importInProgress_) return;
    if (auto* draft = bufferFor(path); draft && draft->dirty()) {
        status_ = qtTrId("library.save_buffer_first");
        emit changed();
        return;
    }
    const bool wholeSong = difficulty == 0;
    if (wholeSong) difficulty = firstMatchingDifficulty(*entry);
    const auto existing = library::existingChartPath(root_, path, entry->record);
    const int openTab = document_->songTabForChart(existing);
    if (openTab >= 0) {
        if (document_->activateSongTab(openTab, difficulty)) emit editorOpened(wholeSong);
        return;
    }

    QPointer<ChartLibraryModel> guard(this);
    const auto open = [guard, path, difficulty, wholeSong](bool accepted) {
        if (!accepted || !guard || !guard->document_) return;
        const auto* entry = guard->entryFor(path);
        if (!entry) return;
        const auto existing = library::existingChartPath(guard->root_, path, entry->record);
        const auto editable = library::editableChartPath(guard->root_, existing, entry->record);
        if (editable.isEmpty()) {
            guard->status_ = qtTrId("library.open_failed").arg(path);
            emit guard->changed();
            return;
        }
        const bool opened = guard->document_->openChartFile(QUrl::fromLocalFile(editable), difficulty);
        if (opened) emit guard->editorOpened(wholeSong);
    };
    document_->requestLeaveDocument(open);
}
QVariantList ChartLibraryModel::proposals()const
{
    QVariantList list;
    for(const auto& c:prepared_) {
        const QString before=QString::fromUtf8(c.before),after=QString::fromUtf8(c.after);
        int start=0;while(start<before.size()&&start<after.size()&&before[start]==after[start])++start;
        start=qMax(0,before.lastIndexOf(QLatin1Char('\n'),qMax(0,start-1))+1);
        list.append(QVariantMap{{"path",c.path},{"before",before.mid(start,2000)},{"after",after.mid(start,2000)}});
    }
    return list;
}
void ChartLibraryModel::applyPrepared()
{
    if(busy_||prepared_.isEmpty())return;
    const auto generation=generation_;const auto changes=prepared_;QPointer<ChartLibraryModel> guard(this);
    requests_->requestConfirmation(qtTrId("library.apply"),qtTrId("library.apply_prompt").arg(changes.size()),qtTrId("library.apply"),
        [guard,generation,changes](bool yes)mutable{
            if(!guard||!yes)return;
            if(guard->busy_||guard->generation_!=generation||guard->prepared_.size()!=changes.size()){
                guard->status_=qtTrId("library.conflict");emit guard->changed();return;
            }
            auto transaction = changes;
            if (guard->writeBatch(&transaction)) {
                guard->undo_ = std::move(transaction);
                guard->prepared_.clear();
                guard->refresh();
                emit guard->changed();
            }
        });
}
void ChartLibraryModel::undoBatch()
{
    if(!canUndoBatch())return;
    auto reverse = undo_;
    for (auto& change : reverse) std::swap(change.before, change.after);
    if (writeBatch(&reverse)) {
        undo_.clear();
        refresh();
        emit changed();
    }
}
void ChartLibraryModel::saveRecovery() { writeRecovery(); }
bool ChartLibraryModel::checkpoint()
{
    recoveryTimer_.stop();
    if(writeRecovery())return true;
    return std::none_of(sessions_.cbegin(),sessions_.cend(),[](const LibraryDocument* session){return session->dirty();})
        && std::none_of(unavailableRecovery_.cbegin(),unavailableRecovery_.cend(),[](const QJsonValue& value){return value.toObject().value("dirty").toBool();});
}
bool ChartLibraryModel::writeRecovery()
{
    QJsonArray sessions=unavailableRecovery_;for(auto*s:sessions_)sessions.append(QJsonObject{{"path",s->path()},{"text",s->text()},
        {"expected",QString::fromLatin1(s->expectedHash.toHex())},{"dirty",s->dirty()}});
    QString error;
    if(!saveJson(recoveryPath(),{{"schema",1},{"root",root_.isEmpty()?deferredRoot_:root_},{"sessions",sessions}},&error)) {
        recoveryFailed_=true;status_=qtTrId("library.recovery_failed").arg(error);emit changed();return false;
    }
    if(recoveryFailed_){recoveryFailed_=false;status_.clear();emit changed();}
    return true;
}
void ChartLibraryModel::restoreRecovery()
{
    const auto saved=loadJson(recoveryPath());if(saved.value("schema").toInt()!=1)return;
    root_=saved.value("root").toString();
    unavailableRecovery_ = saved.value("sessions").toArray();
    if (!library::isManagedLibrary(root_)) {
        deferredRoot_ = root_;
        root_.clear();
        if (!unavailableRecovery_.isEmpty()) status_ = qtTrId("library.recovery_unavailable");
        return;
    }
    restoringSessions_ = !unavailableRecovery_.isEmpty();
    refresh();
}

void ChartLibraryModel::restoreIndexedSessions()
{
    restoringSessions_ = false;
    const auto saved = std::exchange(unavailableRecovery_, QJsonArray{});
    for (const auto& value : saved) {
        const auto object=value.toObject();const auto path=object.value("path").toString();
        if(sessions_.size()>=5){unavailableRecovery_.append(object);continue;}
        openBuffer(path);
        if(!active_||active_->path()!=path){unavailableRecovery_.append(object);continue;}
        if(object.value("dirty").toBool()){
            active_->expectedHash=QByteArray::fromHex(object.value("expected").toString().toLatin1());
            active_->setText(object.value("text").toString());
        }
    }
    if(!unavailableRecovery_.isEmpty())status_=qtTrId("library.recovery_unavailable");
    else if(!sessions_.isEmpty())status_=qtTrId("library.recovered");
}
}
