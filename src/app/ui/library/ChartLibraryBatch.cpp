#include "app/ui/library/ChartLibraryModel.h"
#include "app/ui/document/DocumentModel.h"

#include "app/services/ChartNormalizationPreferences.h"
#include "app/services/ChartZipExport.h"
#include "app/services/ManagedChartLibrary.h"
#include "app/services/PreferenceDocument.h"
#include "app/services/UiRequestService.h"
#include "core/chart/ChartAssetPaths.h"
#include "core/chart/ChartVersion.h"
#include "core/chart/document/AdvancedMetadata.h"
#include <QtMath>
#include "core/chart/parser/SimaiParser.h"

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QRegularExpression>
#include <optional>

namespace miacode::ui {
namespace {
QVariantMap metadataEdits(const SimaiDocument& doc)
{
    QVariantMap fields;
    const double declaredBpm = metadata::fieldValue(doc, "bpm").trimmed().toDouble();
    if (metadata::fieldValue(doc, "wholebpm").trimmed().isEmpty() && qIsFinite(declaredBpm) && declaredBpm > 0)
        fields.insert("wholebpm", QString::number(declaredBpm, 'g', 15));
    const bool fillBpm = !fields.contains("wholebpm") && metadata::fieldValue(doc, "wholebpm").trimmed().isEmpty();
    const QString declaredVersion = QJsonDocument::fromJson(metadata::fieldValue(doc, "metadata").toUtf8())
        .object().value("version").toString().trimmed();
    if (metadata::fieldValue(doc, "version").trimmed().isEmpty() && !declaredVersion.isEmpty()
        && !declaredVersion.contains('\n') && !declaredVersion.contains('\r')) {
        const auto known = chart_version::namedVersion(declaredVersion);
        fields.insert("version", known ? known->name() : declaredVersion);
    }
    const bool fillVersion = !fields.contains("version") && metadata::fieldValue(doc, "version").trimmed().isEmpty();
    const auto timing = simai::buildTimingMetadata(doc);
    std::optional<chart_version::Version> latestVersion;
    std::optional<double> openingBpm;
    bool bpmConflict = false;
    bool versionIncomplete = false;
    // Only an explicit opening tempo establishes a global reference BPM.
    static const QRegularExpression openingTempo(
        QStringLiteral(R"(^(?:\s|\|\|[^\n]*(?:\n|$)|\{\d+\})*\(\s*(\d+(?:\.\d+)?)\s*\))"));
    for (const int slot : doc.difficultyIds()) {
        const auto& difficulty = *doc.difficulty(slot);
        if (difficulty.chart.trimmed().isEmpty()) continue;
        if (fillBpm || fillVersion) {
            const auto parsed = SimaiParser::parseForTimeline(difficulty.chart, timing);
            if (!parsed.ok) {
                versionIncomplete = true;
                bpmConflict = true;
            } else if (!parsed.noteMarkers.isEmpty()) {
                if (fillBpm) {
                    const double bpm = openingTempo.match(difficulty.chart).captured(1).toDouble();
                    if (!qIsFinite(bpm) || bpm <= 0 || (openingBpm && *openingBpm != bpm))
                        bpmConflict = true;
                    else openingBpm = bpm;
                }
                if (fillVersion) {
                    const auto version = chart_version::detect(doc, parsed.noteMarkers);
                    if (!latestVersion || version.family > latestVersion->family
                        || (version.family == latestVersion->family && version.plus))
                        latestVersion = version;
                }
            }
        }
        const auto grade = difficulty.level.trimmed();
        if (!grade.isEmpty() && !grade.contains('.')) continue;
        const auto suffix = QString::number(slot);
        const auto constantKey = "level_constant_" + suffix;
        const auto constant = metadata::fieldValue(doc, constantKey).trimmed();
        const auto next = metadata::displayLevelForConstant(grade.isEmpty() ? constant : grade);
        if (next.isEmpty()) continue;
        if (!grade.isEmpty()) {
            // Keep two existing values intact when their decimal constants disagree.
            if (!constant.isEmpty() && constant.toDouble() != grade.toDouble()) continue;
            if (constant.isEmpty()) fields.insert(constantKey, grade);
        }
        fields.insert("lv_" + suffix, next);
    }
    if (openingBpm && !bpmConflict) fields.insert("wholebpm", QString::number(*openingBpm, 'g', 15));
    if (latestVersion && !versionIncomplete) fields.insert("version", latestVersion->name());
    return fields;
}

QString zipName(const QString& path, bool withoutPv)
{
    return withoutPv ? QFileInfo(path).absolutePath() + '/' + QFileInfo(path).completeBaseName() + "_noPV.zip" : path;
}

QString availableZip(const QDir& folder, const QString& stem)
{
    QString path = folder.filePath(stem + ".zip");
    for (int suffix = 2; QFileInfo::exists(path) || QFileInfo::exists(zipName(path, true)); ++suffix)
        path = folder.filePath(stem + " (" + QString::number(suffix) + ").zip");
    return path;
}

bool readZipInput(const QString& root, const QString& path, const QJsonObject& record,
    const std::atomic_bool* canceled, zip_export::ChartZipInput& input, QString& error)
{
    input.chartPath = record.isEmpty() ? path : library::playbackChartPath(root, record, canceled);
    QByteArray bytes;
    if (input.chartPath.isEmpty() || !library::read(input.chartPath, &bytes, &error)
        || !library::decode(bytes, &input.chartText, &error)) return false;
    input.videoFieldValue = SimaiDocument::fromText(input.chartText).videoPath;
    return true;
}
}

QString ChartLibraryModel::currentChartPath() const
{
    if (!document_ || !document_->hasDocument() || document_->chartWorkspaceSnapshot().origin != ChartDocumentOrigin::Local)
        return {};
    return document_->currentFilePath();
}

QString ChartLibraryModel::currentChartTitle() const
{
    return document_ ? document_->metadataTitle() : QString();
}

QList<ChartLibraryModel::BatchSong> ChartLibraryModel::batchSongs(const QString& currentPath)
{
    QList<BatchSong> songs;
    if (!currentPath.isEmpty()) {
        if (currentPath != currentChartPath()) {
            status_ = qtTrId("library.conflict");
            emit changed();
        } else if (batchFileReady(currentPath)) {
            songs.append({currentPath, document_->metadataTitle(), {}});
        }
        return songs;
    }
    songs.reserve(selected_.size());
    for (const auto& entry : entries_) {
        if (!selected_.contains(entry.path)) continue;
        if (!batchFileReady(entry.path)) return {};
        songs.append({entry.path, entry.title, entry.record});
    }
    return songs;
}

bool ChartLibraryModel::batchFileReady(const QString& path)
{
    const auto* buffer = bufferFor(path);
    if ((!buffer || !buffer->dirty()) && (!document_ || document_->canUpdateSongFile(path))) return true;
    status_ = qtTrId("library.batch_save_first").arg(path);
    emit changed();
    return false;
}

bool ChartLibraryModel::writeBatch(QVector<library::Change>* changes)
{
    for (const auto& change : *changes)
        if (!batchFileReady(change.path)) return false;
    QString error;
    if (!writeChartChanges(changes, &error)) {
        status_ = error;
        emit changed();
        return false;
    }
    for (const auto& change : *changes) {
        if (document_) document_->acceptSongFileUpdate(change.path, change.after);
        if (auto* buffer = bufferFor(change.path)) {
            QString text;
            if (library::decode(change.after, &text, nullptr)) {
                buffer->replaceText(text);
                buffer->markSaved(change.after);
            }
        }
        if (entryFor(change.path)) pendingSavedCharts_.insert(change.path);
    }
    status_ = qtTrId("library.saved");
    return true;
}

void ChartLibraryModel::prepareNormalization(const QString& currentPath)
{
    prepareBatchChanges(false, currentPath);
}

void ChartLibraryModel::prepareMetadataCleanup(const QString& currentPath)
{
    prepareBatchChanges(true, currentPath);
}

void ChartLibraryModel::prepareBatchChanges(bool metadataOnly, const QString& currentPath)
{
    if (busy_) return;
    const auto songs = batchSongs(currentPath);
    if (songs.isEmpty()) return;
    const auto settings = PreferenceDocument::loadPreferencesObject().value("app").toObject().value("preview").toObject();
    const auto options = app_preferences::chartNormalizationOptionsFromPreferences(
        settings, chart_transform::ChartNormalizationOptions{true, false, true});
    const auto generation = ++generation_;
    const auto canceled = cancel_ = std::make_shared<std::atomic_bool>(false);
    busy_ = true;
    prepared_.clear();
    status_ = qtTrId("library.preparing");
    progress_.begin(localizedText("library.title"), localizedText("library.preparing"), true);
    progress_.report(0, status_);
    emit changed();

    worker_ = QThread::create([this, songs, generation, canceled, metadataOnly, options] {
        QVector<library::Change> changes;
        qint64 total = 0;
        int processed = 0;
        QString error;
        for (const auto& song : songs) {
            if (canceled->load()) break;
            QByteArray bytes, edited;
            if (!library::withinRoot(QFileInfo(song.path).absolutePath(), song.path)
                || !library::read(song.path, &bytes, &error)) {
                if (error.isEmpty()) error = qtTrId("library.conflict");
                break;
            }
            if (!metadataOnly) {
                if (!library::normalize(bytes, &edited, &error, options)) break;
            } else {
                QString text;
                if (!library::decode(bytes, &text, &error)) break;
                const auto fields = metadataEdits(SimaiDocument::fromText(text));
                if (!fields.isEmpty() && !patchFields(text, fields, error)) break;
                edited = fields.isEmpty() ? bytes : library::encode(text, bytes);
            }
            if (edited != bytes) {
                if (edited.size() > library::kMaximumFileBytes) {
                    error = qtTrId("library.file_limit");
                    break;
                }
                total += bytes.size() + edited.size();
                if (total > 256LL * 1024 * 1024) {
                    error = qtTrId("library.batch_size_limit");
                    break;
                }
                changes.append({song.path, bytes, edited, {}, song.record.isEmpty()});
            }
            reportProgress(100 * ++processed / songs.size());
        }
        if (!error.isEmpty() && processed < songs.size()) error = songs.at(processed).path + QLatin1Char('\n') + error;
        QMetaObject::invokeMethod(this, [this, generation, canceled, changes = std::move(changes), error]() mutable {
            if (generation != generation_) return;
            finishThread();
            if (canceled->load()) status_ = qtTrId("library.canceled");
            else if (!error.isEmpty()) {
                status_ = error;
                requests_->postNotice(NoticeSeverity::Warning, localizedText("library.title"), error);
            } else {
                prepared_ = std::move(changes);
                status_ = qtTrId("library.prepared").arg(prepared_.size());
            }
            emit changed();
        }, Qt::QueuedConnection);
    });
    worker_->start();
}

void ChartLibraryModel::prepareZipOptions(const QString& currentPath, bool normalizeDefault)
{
    if (busy_) return;
    const auto songs = batchSongs(currentPath);
    if (songs.isEmpty()) return;
    const auto generation = ++generation_;
    const auto canceled = cancel_ = std::make_shared<std::atomic_bool>(false);
    busy_ = true;
    progress_.begin(localizedText("library.batch_zip"), localizedText("export.preparing_package"), true);
    progress_.reportIndeterminate(localizedText("export.preparing_package"));
    emit changed();

    // The index omits videos for archived songs. Resolve the same media as the export worker.
    worker_ = QThread::create([this, songs, root = root_, currentPath, normalizeDefault, generation, canceled] {
        bool hasPv = false;
        for (const auto& song : songs) {
            if (canceled->load()) break;
            zip_export::ChartZipInput input;
            QString error;
            if (readZipInput(root, song.path, song.record, canceled.get(), input, error)
                && !zip_export::packageVideoPath(input).isEmpty()) {
                hasPv = true;
                break;
            }
        }
        QMetaObject::invokeMethod(this, [this, currentPath, normalizeDefault, generation, canceled, hasPv] {
            if (generation != generation_) return;
            finishThread();
            if (canceled->load() || (!currentPath.isEmpty() && currentPath != currentChartPath())) return;
            emit zipOptionsPrepared(currentPath, library::chartZipOptions(normalizeDefault, hasPv));
        }, Qt::QueuedConnection);
    });
    worker_->start();
}

void ChartLibraryModel::chooseSelectedZipOutput(const QVariantMap& options, const QString& currentPath)
{
    if (busy_) return;
    const auto songs = batchSongs(currentPath);
    if (songs.isEmpty()) return;
    FileRequest request;
    request.selectFolder = true;
    request.title = qtTrId("library.batch_zip");
    QPointer<ChartLibraryModel> guard(this);
    requests_->requestFile(request, [guard, generation = generation_, songs, options](const QString& output) {
        if (!guard || output.isEmpty() || guard->busy_ || generation != guard->generation_) return;
        for (const auto& song : songs) if (!guard->batchFileReady(song.path)) return;
        const auto root = guard->root_;
        const auto active = ++guard->generation_;
        const auto canceled = guard->cancel_ = std::make_shared<std::atomic_bool>(false);
        guard->busy_ = true;
        guard->status_ = qtTrId("library.batch_zip");
        guard->progress_.begin(localizedText("library.title"), localizedText("library.batch_zip"), true);
        guard->progress_.report(0, guard->status_);
        emit guard->changed();

        guard->worker_ = QThread::create([guard, songs, output, root, active, canceled, options] {
            int success = 0, failed = 0, processed = 0;
            bool includedPv = false;
            QString firstError;
            const QDir destination(output);
            for (const auto& song : songs) {
                if (canceled->load()) break;
                const auto target = availableZip(destination, zip_export::sanitizedZipStem(song.title));
                const QTemporaryDir stage(destination.filePath(".miacode-zip-XXXXXX"));
                const auto stagedZip = QDir(stage.path()).filePath(QFileInfo(target).fileName());
                zip_export::ChartZipInput input;
                QString error;
                bool published = false;
                if (stage.isValid() && readZipInput(root, song.path, song.record, canceled.get(), input, error)) {
                    input.outputZipPath = stagedZip;
                    const auto result = library::exportChartZip(input, options, [canceled](int, int, const QString&) {
                        return !canceled->load();
                    });
                    error = result.errorMessage;
                    if (result.ok && !canceled->load() && QFile::rename(stagedZip, target)) {
                        published = result.companionPath.isEmpty()
                            || QFile::rename(result.companionPath, zipName(target, true));
                        if (!published) QFile::remove(target);
                        else if (result.includesVideo()) includedPv = true;
                    }
                }
                if (published) ++success;
                else if (!canceled->load()) {
                    ++failed;
                    if (firstError.isEmpty()) {
                        firstError = song.title + " · " + (error.isEmpty() ? qtTrId("library.batch_zip_failed") : error);
                    }
                }
                if (canceled->load()) break;
                guard->reportProgress(100 * ++processed / songs.size());
            }
            QMetaObject::invokeMethod(guard, [guard, active, success, failed, canceled, firstError, options, includedPv] {
                if (!guard || active != guard->generation_) return;
                if (!canceled->load() && success > 0 && failed == 0)
                    library::saveChartZipOptions(options, includedPv);
                guard->finishThread();
                guard->status_ = canceled->load() ? qtTrId("library.batch_zip_canceled").arg(success)
                    : qtTrId("library.batch_zip_done").arg(success).arg(failed);
                if (!firstError.isEmpty()) guard->status_ += QLatin1Char('\n') + firstError;
                emit guard->changed();
            }, Qt::QueuedConnection);
        });
        guard->worker_->start();
    });
}

void ChartLibraryModel::queueSelectedForRender(const QVariantList& difficulties, const QString& currentPath)
{
    if (busy_) return;
    QList<int> requested;
    for (const auto& difficulty : difficulties) {
        const int slot = difficulty.toInt();
        if (SimaiDocument::isDifficultyId(slot) && !requested.contains(slot)) requested.append(slot);
    }
    if (requested.isEmpty()) return;
    const auto songs = batchSongs(currentPath);
    if (songs.isEmpty()) return;
    const auto generation = ++generation_;
    const auto canceled = cancel_ = std::make_shared<std::atomic_bool>(false);
    busy_ = true;
    status_ = qtTrId("library.batch_queue");
    progress_.begin(localizedText("library.title"), localizedText("library.batch_queue"), true);
    progress_.report(0, status_);
    emit changed();
    worker_ = QThread::create([this, songs, requested, root = root_, generation, canceled] {
        QVariantMap charts;
        int processed = 0, skipped = 0;
        for (const auto& song : songs) {
            if (canceled->load()) break;
            const auto path = song.record.isEmpty() ? song.path : library::playbackChartPath(root, song.record, canceled.get());
            QByteArray bytes;
            QString text;
            QVariantList matched;
            if (!path.isEmpty() && !chart_assets::resolveTrackPath(path).isEmpty()
                && library::read(path, &bytes, nullptr) && library::decode(bytes, &text, nullptr)) {
                const auto doc = SimaiDocument::fromText(text);
                for (const int slot : requested) {
                    const auto* difficulty = doc.difficulty(slot);
                    if (difficulty && !difficulty->chart.trimmed().isEmpty()) matched.append(slot);
                }
            }
            if (!matched.isEmpty()) charts.insert(path, matched);
            skipped += requested.size() - matched.size();
            reportProgress(100 * ++processed / songs.size());
        }
        QMetaObject::invokeMethod(this, [this, generation, canceled, charts, skipped] {
            if (generation != generation_) return;
            finishThread();
            if (canceled->load()) status_ = qtTrId("library.canceled");
            else {
                status_ = qtTrId("library.batch_queue_done").arg(charts.size()).arg(skipped);
                if (!charts.isEmpty()) emit renderQueuePrepared(charts);
            }
            emit changed();
        }, Qt::QueuedConnection);
    });
    worker_->start();
}
}
