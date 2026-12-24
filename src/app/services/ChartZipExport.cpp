#include "app/services/ChartZipExport.h"
#include "app/services/ChartLibraryFiles.h"
#include "app/services/ChartNormalizationPreferences.h"
#include "app/services/PreferenceDocument.h"
#include "app/services/StickingChartCopy.h"
#include "app/services/StickingPublicationMetadata.h"
#include "core/chart/document/AdvancedMetadata.h"
#include "core/chart/document/SimaiDocument.h"

#include "core/chart/ChartAssetPaths.h"
#include "media_tools/media/AudioVolumeBalance.h"
#include "media_tools/media/FfmpegProcess.h"
#include "media_tools/media/MediaPrependPolicy.h"
#include "media_tools/media/PvBatchCompressionWorker.h"
#include "media_tools/media/VideoCompression.h"

#include <future>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <algorithm>

namespace miacode::library {
namespace {

using zip_export::ChartZipResult;

struct ZipOption {
    const char* key;
    bool needsPv = false;
};
constexpr ZipOption zipOptions[] = {
    {"withoutPvCopy", true}, {"basicMetadata"}, {"compressVideo", true},
    {"convertSampleRate"}, {"balanceVolume"}, {"normalize"}
};

ChartZipResult processAsset(const QString& path, const zip_export::ChartZipProgressFn& progress,
    const std::function<QString(const media::VideoCompressionCancellation&)>& process)
{
    const QString name = QFileInfo(path).fileName();
    const auto keepGoing = [&] { return !progress || progress(1, 1, name); };
    if (!keepGoing()) return {false, true, {}};
    const auto canceled = std::make_shared<std::atomic_bool>(false);
    auto work = std::async(std::launch::async, process, canceled);
    while (work.wait_for(std::chrono::milliseconds(100)) != std::future_status::ready) {
        if (!canceled->load() && !keepGoing()) canceled->store(true);
    }
    const QString error = work.get();
    if (canceled->load() || !keepGoing()) return {false, true, {}};
    if (!error.isEmpty()) return {false, false, name + QStringLiteral("\n") + error};
    return {true};
}

ChartZipResult prepareMedia(zip_export::ChartZipInput& input, const QVariantMap& options,
    const zip_export::ChartZipProgressFn& progress, std::unique_ptr<QTemporaryDir>& stage)
{
    const bool resample = options.value("convertSampleRate").toBool();
    const bool balance = options.value("balanceVolume").toBool();
    const QString track = (resample || balance) ? chart_assets::resolveTrackPath(input.chartPath) : QString();
    const QString video = options.value("compressVideo").toBool() ? zip_export::packageVideoPath(input) : QString();
    const bool compress = !video.isEmpty() && QFileInfo(video).size() >= media::kPvCompressionHardLimitBytes;
    if (track.isEmpty() && !compress) return {true};

    const auto ffmpeg = media::resolvePvCompressionFfmpegExecutable();
    if (ffmpeg.isEmpty()) return {false, false, qtTrId("media_tools.ffmpeg_was_not_found_place")};
    stage = std::make_unique<QTemporaryDir>(QFileInfo(input.outputZipPath).dir().filePath(".miacode-media-XXXXXX"));
    if (!stage->isValid()) return {false, false, stage->errorString()};
    if (!track.isEmpty()) {
        const QFileInfo info(track);
        input.preparedTrackPath = stage->filePath(info.fileName());
        const auto result = processAsset(track, progress, [&](const auto& canceled) -> QString {
            if (resample) {
                const auto args = media::sampleRateConversionArguments(track, input.preparedTrackPath, info.suffix());
                const auto conversion = media::runFfmpeg(ffmpeg, args, *canceled);
                if (!conversion.ok) return qtTrId("media_tools.processing_audio") + QStringLiteral("\n")
                    + QString::fromUtf8(conversion.log);
            } else {
                QFile source(track);
                if (!source.copy(input.preparedTrackPath)) return source.errorString();
            }
            if (balance) {
                const auto balanced = media::runAudioVolumeBalance(ffmpeg, input.preparedTrackPath,
                    stage->filePath("audio-backup"), *canceled);
                if (balanced.status == media::AudioVolumeBalanceStatus::Failed)
                    return balanced.message.text() + QStringLiteral("\n") + balanced.details;
            }
            return {};
        });
        if (!result.ok) return result;
    }
    if (compress) {
        input.preparedVideoPath = stage->filePath(QFileInfo(video).fileName());
        return processAsset(video, progress, [&](const auto& canceled) -> QString {
            QFile source(video);
            if (!source.copy(input.preparedVideoPath)) return source.errorString();
            const auto compressed = media::runVideoCompression({ffmpeg, input.preparedVideoPath}, canceled);
            return compressed.status == media::VideoCompressionStatus::Compressed ? QString() : compressed.error.text();
        });
    }
    return {true};
}

QString handOrderTimestamp(const QDateTime& time)
{
    const int offsetMinutes = time.offsetFromUtc() / 60;
    const int minutes = qAbs(offsetMinutes);
    QString offset = QString::number(minutes / 60);
    if (minutes % 60 != 0)
        offset += QStringLiteral(":%1").arg(minutes % 60, 2, 10, QLatin1Char('0'));
    return time.toString(QStringLiteral("yyyy/MM/dd")) + QStringLiteral(", UTC")
        + (offsetMinutes < 0 ? QLatin1Char('-') : QLatin1Char('+')) + offset;
}

} // namespace

QVariantMap chartZipOptions(bool normalizeDefault, bool hasPv)
{
    const auto app = PreferenceDocument::loadPreferencesObject().value("app").toObject();
    const auto saved = app.value("chart_zip").toObject();
    QVariantMap options{{"hasPv", hasPv}};
    for (const auto& option : zipOptions) {
        const QString key = QString::fromLatin1(option.key);
        const bool fallback = key == QLatin1String("normalize") && normalizeDefault;
        options.insert(key, (!option.needsPv || hasPv) && saved.value(key).toBool(fallback));
    }
    return options;
}

void saveChartZipOptions(const QVariantMap& options, bool includedPv)
{
    auto preferences = PreferenceDocument::loadPreferencesObject();
    auto app = preferences.value("app").toObject();
    auto saved = app.value("chart_zip").toObject();
    for (const auto& option : zipOptions) {
        // A missing PV can disable controls or disappear after the dialog was opened.
        if (option.needsPv && !includedPv) continue;
        const QString key = QString::fromLatin1(option.key);
        const auto value = options.value(key);
        if (value.typeId() == QMetaType::Bool) saved.insert(key, value.toBool());
    }
    if (saved == app.value("chart_zip").toObject()) return;
    app.insert("chart_zip", saved);
    preferences.insert("app", app);
    PreferenceDocument::savePreferencesObject(preferences);
}

QString handOrderArchiveStem(const SimaiDocument& document, int difficultyId)
{
    const QString title = sticking::publicationFileComponent(document.title, QStringLiteral("未命名"));
    const QString difficultyName = SimaiDocument::difficultyName(difficultyId).remove(QLatin1Char(':'));
    QString constant = metadata::fieldValue(document, QStringLiteral("level_constant_%1").arg(difficultyId));
    if (constant.trimmed().isEmpty()) {
        const auto* difficulty = document.difficulty(difficultyId);
        // Older charts may put the decimal constant directly in lv_N.
        if (difficulty && difficulty->level.contains('.') && !metadata::displayLevelForConstant(difficulty->level).isEmpty())
            constant = difficulty->level;
    }
    return QStringLiteral("【%1】 【%2】 【%3】 【手序拆解】")
        .arg(title, difficultyName, sticking::publicationFileComponent(constant, QStringLiteral("未标注")));
}

zip_export::ChartZipResult exportHandOrderZip(SimaiDocument document, int difficultyId,
    const QString& chartPath, const QString& outputZipPath, const QString& designer,
    const QDateTime& localTime, const zip_export::ChartZipProgressFn& progress)
{
    const auto* difficulty = document.difficulty(difficultyId);
    if (!difficulty || difficulty->chart.trimmed().isEmpty())
        return {false, false, qtTrId("dialog.video_export.error.no_difficulty")};

    for (int id = 1; id <= 7; ++id) {
        if (id == difficultyId) continue;
        document.removeDifficulty(id);
        document.setDesignerForSlot(id, {});
    }
    document.extraFields.removeIf([difficultyId](const SimaiRawField& field) {
        const auto key = field.key.toLower();
        if (key == QLatin1String("sticking_designer") || key == QLatin1String("sticking_time"))
            return true;
        static const QRegularExpression slotField(QStringLiteral(R"(^(?:level_constant|desid|first)_([1-7])$)"));
        const auto match = slotField.match(key);
        return match.hasMatch() && match.captured(1).toInt() != difficultyId;
    });
    const QString name = designer.simplified();
    if (!name.isEmpty()) document.extraFields.append({QStringLiteral("sticking_designer"), name});
    document.extraFields.append({QStringLiteral("sticking_time"), handOrderTimestamp(localTime)});

    zip_export::ChartZipInput input;
    input.chartPath = chartPath;
    input.outputZipPath = outputZipPath;
    input.chartEntryName = QLatin1String(sticking::chartFileName);
    input.videoFieldValue = document.videoPath;
    if (!chartPath.isEmpty()) {
        const auto infoPath = QFileInfo(chartPath).dir().filePath(sticking::publicationInfoName(document, difficultyId));
        if (QFileInfo(infoPath).isFile()) input.companionTextPath = infoPath;
        if (!document.videoPath.isEmpty()) {
            const QString pv = zip_export::packageVideoPath(input);
            const QString background = chart_assets::resolveBackgroundMediaPath(chartPath, false);
            const QString resolved = chart_assets::resolveChartVideoPath(chartPath, document.videoPath);
            if (!pv.isEmpty()) document.videoPath = QFileInfo(pv).fileName();
            else if (!background.isEmpty() && resolved == background) document.videoPath = QFileInfo(background).fileName();
            else document.videoPath.clear();
        }
    }
    input.chartText = document.toText();
    return zip_export::packChartToZip(input, progress);
}

zip_export::ChartZipResult exportChartZip(zip_export::ChartZipInput input, const QVariantMap& options,
    const zip_export::ChartZipProgressFn& progress)
{
    if (options.value("normalize").toBool()) {
        const auto preview = PreferenceDocument::loadPreferencesObject().value("app").toObject().value("preview").toObject();
        const auto settings = app_preferences::chartNormalizationOptionsFromPreferences(preview, {true, false, true});
        QByteArray output;
        QString error;
        if (!normalize(input.chartText.toUtf8(), &output, &error, settings)) return {false, false, error};
        input.chartText = QString::fromUtf8(output);
    }
    std::unique_ptr<QTemporaryDir> mediaStage;
    const auto prepared = prepareMedia(input, options, progress, mediaStage);
    if (!prepared.ok) return prepared;
    const bool basic = options.value("basicMetadata").toBool();
    const bool paired = options.value("withoutPvCopy").toBool() && !zip_export::packageVideoPath(input).isEmpty();
    if (!basic && !paired) return zip_export::packChartToZip(input, progress);

    auto document = SimaiDocument::fromText(input.chartText);
    if (basic) {
        static const QSet<QString> playbackFields{"wholebpm", "whole_time_signature", "clock_count",
            "seek", "wait", "pvstart", "pvlen", "demo_seek", "demo_len"};
        document.extraFields.removeIf([](const SimaiRawField& field) {
            return !playbackFields.contains(field.key.toLower());
        });
        for (const int slot : document.difficultyIds()) {
            auto& level = document.difficulty(slot)->level;
            if (!level.contains('.')) continue;
            const auto displayed = metadata::displayLevelForConstant(level);
            if (!displayed.isEmpty()) level = displayed;
        }
        input.chartText = document.toText();
    }
    if (!paired) return zip_export::packChartToZip(input, progress);

    const QFileInfo target(input.outputZipPath);
    QTemporaryDir stage(target.dir().filePath(".miacode-zip-pair-XXXXXX"));
    if (!stage.isValid()) return {false, false, stage.errorString()};
    auto companion = input;
    companion.outputZipPath = stage.filePath("without-pv.zip");
    companion.includeVideo = false;
    document.videoPath.clear();
    companion.chartText = document.toText();
    auto result = zip_export::packChartToZip(companion, progress);
    if (!result.ok) return result;

    // The picker only confirms overwriting the main file. Never overwrite an existing companion.
    const auto stem = target.completeBaseName() + QStringLiteral("_noPV");
    QString destination = target.dir().filePath(stem + ".zip");
    for (int suffix = 2; QFileInfo::exists(destination); ++suffix)
        destination = target.dir().filePath(QStringLiteral("%1_%2.zip").arg(stem).arg(suffix));
    if (!QFile::rename(companion.outputZipPath, destination))
        return {false, false, QStringLiteral("Cannot create %1").arg(destination)};
    result = zip_export::packChartToZip(input, progress);
    // The PV may have disappeared while writing the companion.
    if (result.ok && result.includesVideo()) result.companionPath = destination;
    else if (!QFile::remove(destination)) {
        result.ok = false;
        result.canceled = false;
        result.errorMessage += QStringLiteral("\n%1").arg(destination);
    }
    return result;
}
}
