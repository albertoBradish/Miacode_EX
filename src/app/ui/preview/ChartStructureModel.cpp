#include "app/ui/preview/ChartStructureModel.h"

#include "app/services/PreferenceDocument.h"
#include "app/services/ChartWorkspace.h"
#include "audio/bass/OfflineAudioDecoder.h"
#include "common/RuntimePaths.h"
#include "common/TaskCancellation.h"
#include "core/chart/ChartAssetPaths.h"
#include "core/chart/model/TimelineMarkerOffset.h"

#include <QDataStream>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <type_traits>

namespace miacode::ui {
namespace {

using namespace chart_structure;
using namespace chart_preview;

constexpr qsizetype kMaxCacheFrames = 16000;
constexpr qsizetype kMaxCacheSpans = 256000;
constexpr qint64 kMaxAudioBytes = 128 * 1024 * 1024;
constexpr double kMaxAudioSeconds = 15.0 * 60.0;

QString hash(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QString audioHash(const QString& path, const std::atomic_bool& cancelled)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() <= 0 || file.size() > kMaxAudioBytes) return {};
    QCryptographicHash digest(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        if (cancelled.load(std::memory_order_relaxed)) return {};
        const QByteArray chunk = file.read(1024 * 1024);
        if (chunk.isEmpty()) return {};
        digest.addData(chunk);
    }
    return QString::fromLatin1(digest.result().toHex());
}

QDataStream& operator<<(QDataStream& stream, const AudioFrame& frame)
{
    return stream << frame.energy << frame.flux << frame.lowBand << frame.highBand;
}

QDataStream& operator>>(QDataStream& stream, AudioFrame& frame)
{
    return stream >> frame.energy >> frame.flux >> frame.lowBand >> frame.highBand;
}

QDataStream& operator<<(QDataStream& stream, const PressureFrame& frame)
{
    return stream << frame.density << frame.simultaneous << frame.held << frame.slides
        << frame.movement << frame.rhythm << frame.hybrid << frame.endurance << frame.strength;
}

QDataStream& operator>>(QDataStream& stream, PressureFrame& frame)
{
    return stream >> frame.density >> frame.simultaneous >> frame.held >> frame.slides
        >> frame.movement >> frame.rhythm >> frame.hybrid >> frame.endurance >> frame.strength;
}

QDataStream& operator<<(QDataStream& stream, const HandOrderPressureFrame& frame)
{
    return stream << frame.leftOccupancy << frame.rightOccupancy << frame.leftMovement
        << frame.rightMovement << frame.alternation;
}

QDataStream& operator>>(QDataStream& stream, HandOrderPressureFrame& frame)
{
    return stream >> frame.leftOccupancy >> frame.rightOccupancy >> frame.leftMovement
        >> frame.rightMovement >> frame.alternation;
}

template<typename Curve>
bool readCache(const QString& path, Curve& result)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    QDataStream stream(&file);
    stream.setVersion(QDataStream::Qt_6_0);
    quint32 version = 0;
    qint32 count = 0;
    Curve curve;
    stream >> version >> count >> curve.durationSeconds >> curve.secondsPerFrame;
    if (version != kDropAlgorithmVersion || count <= 0 || count > kMaxCacheFrames
        || !std::isfinite(curve.durationSeconds) || curve.durationSeconds <= 0.0
        || !std::isfinite(curve.secondsPerFrame) || curve.secondsPerFrame <= 0.0
        || std::ceil(curve.durationSeconds / curve.secondsPerFrame) != count) return false;
    curve.frames.resize(count);
    for (auto& frame : curve.frames) stream >> frame;
    if constexpr (std::is_same_v<Curve, PressureCurve>) {
        qint32 spanCount = 0;
        stream >> spanCount;
        if (spanCount < 0 || spanCount > kMaxCacheSpans) return false;
        curve.spans.resize(spanCount);
        double previousEnd = 0.0;
        for (auto& span : curve.spans) {
            stream >> span.startSecond >> span.endSecond >> span.strength >> span.enduranceAtStart >> span.enduranceAtEnd;
            if (!(span.startSecond >= previousEnd && span.endSecond > span.startSecond
                && span.endSecond <= curve.durationSeconds && span.strength > 0.0 && span.strength <= 1.0
                && std::isfinite(span.enduranceAtStart) && span.enduranceAtStart >= 0.0
                && std::isfinite(span.enduranceAtEnd) && span.enduranceAtEnd >= 0.0)) return false;
            previousEnd = span.endSecond;
        }
    }
    if (stream.status() != QDataStream::Ok || !file.atEnd()) return false;
    result = std::move(curve);
    return true;
}

template<typename Curve>
void writeCache(const QString& path, const Curve& curve)
{
    if (curve.frames.isEmpty() || curve.frames.size() > kMaxCacheFrames) return;
    if constexpr (std::is_same_v<Curve, PressureCurve>) {
        if (curve.spans.size() > kMaxCacheSpans) return;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return;
    QDataStream stream(&file);
    stream.setVersion(QDataStream::Qt_6_0);
    stream << static_cast<quint32>(kDropAlgorithmVersion) << static_cast<qint32>(curve.frames.size())
        << curve.durationSeconds << curve.secondsPerFrame;
    for (const auto& frame : curve.frames) stream << frame;
    if constexpr (std::is_same_v<Curve, PressureCurve>) {
        stream << static_cast<qint32>(curve.spans.size());
        for (const auto& span : curve.spans)
            stream << span.startSecond << span.endSecond << span.strength << span.enduranceAtStart << span.enduranceAtEnd;
    }
    if (stream.status() == QDataStream::Ok) file.commit();
}

QString cachePath(const QString& root, const char* kind, const QString& key)
{
    if (root.isEmpty()) return {};
    return QDir(root).filePath(QStringLiteral("%1-v%2-%3.bin")
        .arg(QString::fromLatin1(kind)).arg(kDropAlgorithmVersion).arg(key));
}

} // namespace

ChartStructureModel::ChartStructureModel(ChartWorkspace& workspace, QObject* parent)
    : QObject(parent), workspace_(workspace)
{
    const auto ui = PreferenceDocument::loadPreferencesObject().value(QStringLiteral("ui")).toObject();
    const auto style = ui.value(QStringLiteral("pressure_heatmap_style")).toString(QStringLiteral("overlay"));
    if (style == QLatin1String("off") || style == QLatin1String("youtube")) heatmapStyle_ = style;
    if (style == QLatin1String("classic")) heatmapStyle_ = QStringLiteral("youtube");
    pool_.setMaxThreadCount(1);
    pool_.setThreadPriority(QThread::LowPriority);
    debounce_.setSingleShot(true);
    debounce_.setInterval(450);
    connect(&debounce_, &QTimer::timeout, this, &ChartStructureModel::run);
    connect(&workspace_, &ChartWorkspace::changed, this, [this] { refresh(); });
    connect(&watcher_, &QFileSystemWatcher::fileChanged, this, [this] { refresh(true); });
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, [this] { refresh(); });
    refresh();
}

void ChartStructureModel::setHeatmapStyle(const QString& style)
{
    if (style != QLatin1String("off") && style != QLatin1String("youtube") && style != QLatin1String("overlay")) return;
    if (heatmapStyle_ == style) return;
    heatmapStyle_ = style;
    auto preferences = PreferenceDocument::loadPreferencesObject();
    auto ui = preferences.value(QStringLiteral("ui")).toObject();
    ui.insert(QStringLiteral("pressure_heatmap_style"), style);
    preferences.insert(QStringLiteral("ui"), ui);
    PreferenceDocument::savePreferencesObject(preferences);
    emit heatmapStyleChanged();
}

ChartStructureModel::~ChartStructureModel()
{
    stopCurrentTask();
    pool_.waitForDone();
}

bool ChartStructureModel::Input::hasSameContent(const Input& other) const
{
    return generation == other.generation && difficulty == other.difficulty
        && chartPath == other.chartPath && chart == other.chart && timing == other.timing && first == other.first
        && allowNegativeHs == other.allowNegativeHs && handOrderEnabled == other.handOrderEnabled
        && audioPath == other.audioPath && audioSize == other.audioSize && audioModified == other.audioModified;
}

void ChartStructureModel::setHandOrderFeaturesEnabled(bool enabled)
{
    if (handOrderEnabled_ == enabled) return;
    handOrderEnabled_ = enabled;
    refresh(true);
}

void ChartStructureModel::refresh(bool audioChanged)
{
    const auto snapshot = workspace_.snapshot();
    const auto& document = workspace_.document();
    Input next;
    next.handOrderEnabled = handOrderEnabled_;
    next.generation = snapshot.documentOpenGeneration;
    next.revision = snapshot.revision;
    next.difficulty = snapshot.activeDifficultyId;
    if (const auto* difficulty = document.difficulty(next.difficulty)) next.chart = difficulty->chart;
    next.chartPath = snapshot.filePath;
    next.timing = simai::buildTimingMetadata(document);
    next.first = timeline::offset::parsedFirstSeconds(document.first);
    next.allowNegativeHs = SimaiParser::allowNegativeHsEnabled();
    next.audioPath = chart_assets::resolveTrackPath(next.chartPath);
    if (!next.audioPath.isEmpty()) {
        const QFileInfo audio(next.audioPath);
        next.audioSize = audio.size();
        next.audioModified = audio.lastModified().toMSecsSinceEpoch();
    }
    const bool reset = !input_.hasSameContent(next) || audioChanged;
    if (reset || input_.revision != next.revision) {
        determining_ = false;
        dropCache_.clear();
    }
    if (reset) {
        stopCurrentTask();
        result_.reset();
        cancelled_ = false;
        next.chartFingerprint = dropChartFingerprint(document, next.difficulty);
        input_ = std::move(next);
        updateWatches();
        schedule();
    } else {
        input_.revision = next.revision;
    }
    emit changed();
}

void ChartStructureModel::updateWatches()
{
    const QString directory = input_.chartPath.isEmpty() ? QString() : QFileInfo(input_.chartPath).absolutePath();
    const QStringList files = watcher_.files();
    const QStringList directories = watcher_.directories();
    for (const QString& path : files) if (path != input_.audioPath) watcher_.removePath(path);
    for (const QString& path : directories) if (path != directory) watcher_.removePath(path);
    if (!directory.isEmpty() && !directories.contains(directory)) watcher_.addPath(directory);
    if (!input_.audioPath.isEmpty() && !files.contains(input_.audioPath)) watcher_.addPath(input_.audioPath);
}

void ChartStructureModel::schedule()
{
    if (input_.difficulty == 0 || input_.chart.trimmed().isEmpty() || cancelled_ || result_ || playing_) return;
    if (!cancellation_) debounce_.start(lowPerformanceMode_ ? 1200 : 450);
}

void ChartStructureModel::run()
{
    if (input_.difficulty == 0 || cancelled_ || playing_ || result_ || cancellation_) return;
    QString cache = QDir(runtime_paths::cacheDirectory()).filePath(QStringLiteral("chart-structure"));
    if (QFileInfo(cache).isSymLink() || !QDir().mkpath(cache)
        || QFileInfo(cache).canonicalFilePath().compare(cache, Qt::CaseInsensitive) != 0) cache.clear();
    cancellation_ = std::make_shared<std::atomic_bool>(false);
    const quint64 sequence = ++sequence_;
    pool_.start([this, input = input_, sequence, cache, cancellation = cancellation_] {
        task::CancellationScope scope(cancellation);
        Result result;
        try {
            result = calculate(input, cache, *cancellation);
        } catch (const task::Cancelled&) {
            return;
        }
        if (cancellation->load(std::memory_order_relaxed)) return;
        QMetaObject::invokeMethod(this, [this, input, sequence, result = std::move(result)]() mutable {
            acceptResult(input, sequence, std::move(result));
        }, Qt::QueuedConnection);
    });
    emit changed();
}

void ChartStructureModel::stopCurrentTask()
{
    debounce_.stop();
    if (cancellation_) cancellation_->store(true, std::memory_order_relaxed);
    cancellation_.reset();
    pool_.clear();
    ++sequence_;
}

ChartStructureModel::Result ChartStructureModel::calculate(
    const Input& input, const QString& cacheRoot, const std::atomic_bool& cancelled)
{
    Result result;
    AudioFeatures audio;
    result.audioHash = audioHash(input.audioPath, cancelled);
    if (!result.audioHash.isEmpty() && !cancelled.load(std::memory_order_relaxed)) {
        const QString cache = cachePath(cacheRoot, "audio", result.audioHash);
        if (!readCache(cache, audio)) {
            const auto decoded = audio_decode::decodeFileToMono(input.audioPath, 8000, kMaxAudioSeconds, &cancelled);
            audio = analyzeAudio(decoded.samples, decoded.sampleRate, &cancelled);
            if (cancelled.load(std::memory_order_relaxed)) return {};
            if (audioHash(input.audioPath, cancelled) != result.audioHash) {
                result.staleAudio = true;
                return result;
            }
            if (!cancelled.load(std::memory_order_relaxed)) writeCache(cache, audio);
        }
    }
    if (cancelled.load(std::memory_order_relaxed)) return {};
    result.audioAvailable = !audio.frames.isEmpty();
    result.audioDuration = audio.durationSeconds;
    const QString pressureKey = hash((input.chartFingerprint + '|' + QString::number(result.audioDuration, 'g', 17)).toUtf8());
    const QString cache = cachePath(cacheRoot, "pressure", pressureKey);
    std::optional<SimaiParseResult> parsed;
    result.validChart = readCache(cache, result.pressure);
    if (!result.validChart) {
        parsed = SimaiParser::parseForTimeline(input.chart, input.timing);
        result.validChart = parsed->ok;
        result.pressure = estimatePressure(*parsed, input.first, result.audioDuration);
        if (result.validChart && !cancelled.load(std::memory_order_relaxed)) writeCache(cache, result.pressure);
    }
    if (input.handOrderEnabled && result.validChart && input.chart.contains(QLatin1Char('~')) && !result.pressure.frames.isEmpty()) {
        const QString handCache = cachePath(cacheRoot, "hand-pressure", pressureKey);
        if (!readCache(handCache, result.handPressure)
            || result.handPressure.frames.size() != result.pressure.frames.size()
            || result.handPressure.durationSeconds != result.pressure.durationSeconds
            || result.handPressure.secondsPerFrame != result.pressure.secondsPerFrame) {
            if (!parsed) parsed = SimaiParser::parseForTimeline(input.chart, input.timing);
            result.handPressure = estimateHandOrderPressure(parsed->noteMarkers, input.first,
                result.pressure.durationSeconds, result.pressure.secondsPerFrame, static_cast<int>(result.pressure.frames.size()));
            if (!cancelled.load(std::memory_order_relaxed)) writeCache(handCache, result.handPressure);
        }
    }
    if (result.audioAvailable && result.validChart) {
        result.fingerprint = combineDropFingerprints(input.chartFingerprint, result.audioHash);
        result.candidates = recommendDrops(audio, result.pressure);
    }
    return result;
}

void ChartStructureModel::acceptResult(const Input& input, quint64 sequence, Result result)
{
    if (sequence != sequence_) return;
    cancellation_.reset();
    const auto snapshot = workspace_.snapshot();
    if (!input_.hasSameContent(input) || input_.revision != snapshot.revision
        || input.generation != snapshot.documentOpenGeneration || input.difficulty != snapshot.activeDifficultyId
        || input.allowNegativeHs != SimaiParser::allowNegativeHsEnabled()) {
        refresh();
        schedule();
        return;
    }
    const QFileInfo audio(input.audioPath);
    if (result.staleAudio || (!input.audioPath.isEmpty() && (!audio.exists() || audio.size() != input.audioSize
        || audio.lastModified().toMSecsSinceEpoch() != input.audioModified))) {
        refresh(true);
        return;
    }
    result_ = std::move(result);
    if (determining_) applyRecommendation();
    emit changed();
}

bool ChartStructureModel::available() const { return input_.difficulty > 0 && !input_.chart.trimmed().isEmpty(); }
bool ChartStructureModel::pressureAvailable() const { return result_ && !result_->pressure.frames.isEmpty(); }
bool ChartStructureModel::pending() const { return debounce_.isActive() || cancellation_ != nullptr; }
bool ChartStructureModel::dropAvailable() const { return !drops(input_.difficulty).regions.ranges.isEmpty(); }

QVariantList ChartStructureModel::dropRanges() const
{
    QVariantList values;
    for (const auto range : drops(input_.difficulty).regions.ranges)
        values.append(QVariantMap{{QStringLiteral("start"), range.startSeconds},
            {QStringLiteral("end"), range.endSeconds}});
    return values;
}

double ChartStructureModel::mediaDuration() const
{
    if (result_ && result_->audioDuration > 0.0) return result_->audioDuration;
    return result_ ? std::max(playbackDuration_, result_->pressure.durationSeconds) : playbackDuration_;
}

QString ChartStructureModel::inputFingerprint() const { return result_ ? result_->fingerprint : QString(); }

QString ChartStructureModel::audioFingerprint() const { return result_ ? result_->audioHash : QString(); }

QString ChartStructureModel::inputFingerprintForDifficulty(int difficultyId) const
{
    if (difficultyId == input_.difficulty) return inputFingerprint();
    if (audioFingerprint().isEmpty()) return {};
    const auto stored = storedDropSelection(workspace_.document(), difficultyId);
    if (!stored || stored->source != DropSource::Auto) return {};
    return dropInputFingerprint(workspace_.document(), difficultyId, audioFingerprint());
}

const ChartStructureModel::DropCache& ChartStructureModel::drops(int id, bool requireGrid) const
{
    auto& cache = dropCache_[id];
    const auto& document = workspace_.document();
    const auto* difficulty = document.difficulty(id);
    if (!difficulty) return cache;
    if (!cache.gridReady && (requireGrid || difficulty->chart.contains(QStringLiteral("|| Drop ")))) {
        cache.grid = SimaiParser::parseGrid(difficulty->chart, simai::buildTimingMetadata(document));
        cache.gridReady = true;
    }
    const auto duration = mediaDuration();
    const auto fingerprint = inputFingerprintForDifficulty(id);
    if (cache.duration != duration || cache.fingerprint != fingerprint || cache.revision != input_.revision) {
        cache.duration = duration;
        cache.fingerprint = fingerprint;
        cache.revision = input_.revision;
        cache.regions = readDropRegions(document, id, fingerprint, duration, &cache.grid);
    }
    return cache;
}

MediaRanges ChartStructureModel::effectiveDropsForDifficulty(int id) const
{
    return drops(id).regions.ranges;
}

std::optional<DropSelection> ChartStructureModel::effectiveDropForDifficulty(int id) const
{
    const auto& regions = drops(id).regions;
    if (regions.ranges.isEmpty()) return {};
    if (!regions.annotated) return readDropSelection(workspace_.document(), id, inputFingerprintForDifficulty(id), mediaDuration());
    return DropSelection{regions.ranges.last(), DropSource::Manual, {}};
}

QVariantMap ChartStructureModel::demoSuggestion(int id) const
{
    const auto selection = effectiveDropForDifficulty(id);
    if (!selection) return {};
    const auto& range = selection->range;
    return {{QStringLiteral("start"), range.startSeconds}, {QStringLiteral("end"), range.endSeconds}};
}

QString ChartStructureModel::status() const
{
    if (drops(input_.difficulty).regions.malformed) return qtTrId("structure.invalid_pair");
    const auto selection = effectiveDropForDifficulty(input_.difficulty);
    if (selection) {
        if (selection->source == DropSource::Auto) return qtTrId("structure.detected");
        if (result_ && !selection->inputFingerprint.isEmpty() && selection->inputFingerprint != result_->audioHash)
            return qtTrId("structure.manual_audio_changed");
        return qtTrId("structure.manual");
    }
    if (pending()) return qtTrId("structure.analyzing");
    if (cancelled_) return qtTrId("structure.canceled");
    if (!result_) return qtTrId("structure.wait_for_pause");
    if (!result_->validChart) return qtTrId("structure.syntax_estimate");
    if (!result_->audioAvailable) return qtTrId("structure.no_audio");
    if (!result_->candidates.isEmpty()) return qtTrId("structure.determine");
    return qtTrId("structure.no_clear_drop");
}

void ChartStructureModel::setPlaying(bool playing)
{
    if (playing_ == playing) return;
    playing_ = playing;
    if (playing_) {
        determining_ = false;
        stopCurrentTask();
    }
    else schedule();
    emit changed();
}

void ChartStructureModel::setLowPerformanceMode(bool enabled)
{
    if (lowPerformanceMode_ == enabled) return;
    lowPerformanceMode_ = enabled;
    if (debounce_.isActive()) schedule();
}

void ChartStructureModel::setPlaybackDuration(double seconds)
{
    if (!std::isfinite(seconds) || seconds < 0.0 || seconds == playbackDuration_) return;
    playbackDuration_ = seconds;
    emit changed();
}

QVariantList ChartStructureModel::heatmapSpans(double start, double end) const
{
    QVariantList values;
    if (!result_ || !std::isfinite(start) || !std::isfinite(end) || end <= start) return values;
    const auto& spans = result_->pressure.spans;
    const auto first = std::upper_bound(spans.cbegin(), spans.cend(), start,
        [](double time, const PressureSpan& span) { return time < span.endSecond; });
    for (auto span = first; span != spans.cend() && span->startSecond < end; ++span) {
        values.append(std::max(start, span->startSecond));
        values.append(std::min(end, span->endSecond));
        values.append(span->strength);
    }
    return values;
}

QVariantMap ChartStructureModel::pressureAt(double seconds) const
{
    if (!result_ || result_->pressure.frames.isEmpty() || !std::isfinite(seconds)
        || seconds < 0.0 || seconds >= result_->pressure.durationSeconds) return {};
    const auto& curve = result_->pressure;
    const auto index = std::min(curve.frames.size() - 1, static_cast<qsizetype>(seconds / curve.secondsPerFrame));
    const auto sample = samplePressure(curve, seconds);
    const auto frame = sample.strength > 0.0 ? curve.frames.at(index) : PressureFrame{};
    QVariantMap values{{QStringLiteral("density"), frame.density}, {QStringLiteral("simultaneous"), frame.simultaneous},
        {QStringLiteral("held"), frame.held}, {QStringLiteral("slides"), frame.slides},
        {QStringLiteral("movement"), frame.movement}, {QStringLiteral("rhythm"), frame.rhythm},
        {QStringLiteral("hybrid"), frame.hybrid}, {QStringLiteral("endurance"), sample.endurance},
        {QStringLiteral("strength"), sample.strength}};
    if (handOrderEnabled_ && sample.strength > 0.0 && index < result_->handPressure.frames.size()) {
        const auto& hands = result_->handPressure.frames.at(index);
        values.insert(QStringLiteral("leftOccupancy"), hands.leftOccupancy);
        values.insert(QStringLiteral("rightOccupancy"), hands.rightOccupancy);
        values.insert(QStringLiteral("leftMovement"), hands.leftMovement);
        values.insert(QStringLiteral("rightMovement"), hands.rightMovement);
        values.insert(QStringLiteral("alternation"), hands.alternation);
    }
    return values;
}

std::optional<DropEdit> ChartStructureModel::selectionEdit(int difficulty, quint64 revision,
    quint64 generation, const QString& text, int start, int end) const
{
    if (!available() || difficulty != input_.difficulty || revision != input_.revision
        || generation != input_.generation || text != input_.chart || workspace_.isNetPreview()) return {};
    bool valid = false;
    timeline::offset::parsedFirstSeconds(workspace_.document().first, &valid);
    if (!valid) return {};
    const auto& cache = drops(difficulty, true);
    return planDropEdit(text, cache.grid, cache.regions, input_.first, mediaDuration(), start, end);
}

bool ChartStructureModel::canSetDropFromEditorSelection(
    int difficulty, qulonglong revision, qulonglong generation, const QString& text, int start, int end)
{
    return selectionEdit(difficulty, revision, generation, text, start, end).has_value();
}

bool ChartStructureModel::requestEdit(const DropEdit& edit)
{
    const auto before = input_.revision;
    emit editRequested(edit.begin, edit.end, edit.replacement, input_.difficulty, before, input_.generation);
    return workspace_.snapshot().revision != before;
}

bool ChartStructureModel::setDropFromEditorSelection(
    int difficulty, qulonglong revision, qulonglong generation, const QString& text, int start, int end)
{
    const auto edit = selectionEdit(difficulty, revision, generation, text, start, end);
    return edit && requestEdit(*edit);
}

void ChartStructureModel::determineDrop()
{
    if (!available() || workspace_.isNetPreview()) return;
    if (playing_ && !result_) {
        emit determinationFeedback(qtTrId("structure.wait_for_pause"));
        return;
    }
    cancelled_ = false;
    determining_ = true;
    if (result_) applyRecommendation();
    else if (!cancellation_) debounce_.start(0);
    emit changed();
}

void ChartStructureModel::applyRecommendation()
{
    determining_ = false;
    bool valid = false;
    timeline::offset::parsedFirstSeconds(workspace_.document().first, &valid);
    const auto& cache = drops(input_.difficulty, true);
    if (!valid || cache.regions.malformed) {
        emit determinationFeedback(qtTrId("structure.invalid_pair"));
        return;
    }
    // The editor transaction synchronously invalidates the analysis result.
    const auto candidates = result_->candidates;
    for (const auto& candidate : candidates) {
        const auto edit = planDropEdit(input_.chart, cache.grid, cache.regions, input_.first,
            mediaDuration(), 0, 0, candidate.range);
        if (edit) {
            const bool applied = requestEdit(*edit);
            emit determinationFeedback(applied ? qtTrId("structure.added") : qtTrId("editor.transform_review_stale"));
            return;
        }
    }
    emit determinationFeedback(!result_->audioAvailable ? qtTrId("structure.no_audio")
        : qtTrId("structure.no_clear_drop"));
}

void ChartStructureModel::cancelAnalysis()
{
    stopCurrentTask();
    determining_ = false;
    cancelled_ = true;
    emit changed();
}

} // namespace miacode::ui
