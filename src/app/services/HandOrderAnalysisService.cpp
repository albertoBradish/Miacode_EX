#include "app/services/HandOrderAnalysisService.h"
#include "app/services/HandOrderProgressEstimate.h"
#include "core/analysis/hand_order/CombinedHandOrder.h"
#include "core/chart/parser/HandOrderAnnotationSyntax.h"
#include <QElapsedTimer>
#include <utility>

namespace miacode {
namespace {
using Edit = editor::SimaiTextEditResult;
using Work = hand_order::HandOrderProgress;

Edit verifiedEdit(const QString& text, int begin, int end, int caret, const simai::SimaiTimingMetadata& timing,
    const SimaiParseResult& parsed, const hand_order::BasicResult& result)
{
    const auto& patches = result.patches;
    if (!result.error.isEmpty() || patches.isEmpty()) return {};
    QString replacement;
    int cursor = patches.first().start;
    int mapped = caret;
    if (cursor < begin) return {};
    for (const auto& patch : patches) {
        if (patch.start < cursor || patch.end < patch.start || patch.end > end) return {};
        const auto original = text.mid(patch.start, patch.end - patch.start);
        if (!hand_order::splitToken(original).suffix.isEmpty()) return {};
        replacement += QStringView(text).sliced(cursor, patch.start - cursor);
        if (caret >= patch.end) mapped += int(patch.text.size()) - (patch.end - patch.start);
        replacement += patch.text;
        cursor = patch.end;
    }
    const int start = patches.first().start;
    const auto updated = text.left(start) + replacement + text.mid(cursor);
    const auto verified = SimaiParser::validateSyntax(updated, timing);
    // The solver has verified native markers, including compact pairs expanded with '/'.
    if (!verified.ok || !verified.annotationErrors.isEmpty()
        || verified.noteMarkers.size() != parsed.noteMarkers.size()) return {};
    Edit edit;
    edit.consumed = true;
    edit.transaction = {start, start + int(replacement.size()), true, start, cursor, replacement, -1};
    if (caret >= 0) edit.transaction.anchor = edit.transaction.position = mapped;
    return edit;
}
}

HandOrderAnalysisService::HandOrderAnalysisService(ChartWorkspace& workspace, AnalysisService* analysis, QObject* parent)
    : QObject(parent), workspace_(workspace), analysis_(analysis)
{
    worker_.setMaxThreadCount(1);
    connect(&workspace_, &ChartWorkspace::changed, this, [this] {
        if (!pending() && !result_.consumed && message_.text().isEmpty()) return;
        const bool interrupted = pending();
        reset();
        finish(interrupted ? localizedText("hand_order.auto.stale") : LocalizedText{});
    });
}

HandOrderAnalysisService::~HandOrderAnalysisService()
{
    reset();
    worker_.waitForDone();
}

void HandOrderAnalysisService::setJobProgress(JobProgressService* progress)
{
    if (progress_) disconnect(progress_, nullptr, this, nullptr);
    reset();
    progress_ = progress;
    if (!progress_) return;
    connect(progress_, &JobProgressService::cancellationRequested, this, [this](quint64 token) {
        if (token == token_) cancel();
    });
    connect(progress_, &JobProgressService::pauseRequested, this, [this](quint64 token, bool paused) {
        if (token == token_ && execution_) execution_->setPaused(paused);
    });
}

void HandOrderAnalysisService::reset()
{
    ++sequence_;
    if (cancellation_) cancellation_->store(true);
    if (execution_) execution_->wake();
    cancellation_.reset();
    execution_.reset();
    result_ = {};
    source_.clear();
    identity_ = {};
    if (progress_ && token_ && progress_->token() == token_) progress_->end();
    token_ = 0;
}

void HandOrderAnalysisService::cancel()
{
    reset();
    finish(localizedText("hand_order.auto.cancelled"));
}

bool HandOrderAnalysisService::current() const
{
    const auto now = workspace_.snapshot();
    const auto* difficulty = workspace_.document().difficulty(now.activeDifficultyId);
    return now.hasDocument && difficulty && !workspace_.isNetPreview()
        && now.documentOpenGeneration == identity_.documentOpenGeneration && now.revision == identity_.revision
        && now.activeDifficultyId == identity_.activeDifficultyId && now.filePath == identity_.filePath
        && now.sourceText == identity_.sourceText && difficulty->chart == source_
        && SimaiParser::allowNegativeHsEnabled() == allowNegativeHs_;
}

void HandOrderAnalysisService::finish(const LocalizedText& message)
{
    cancellation_.reset();
    execution_.reset();
    message_ = message;
    if (progress_ && token_ && progress_->token() == token_) progress_->end();
    token_ = 0;
    emit changed();
}

bool HandOrderAnalysisService::request(const QString& text, int begin, int end)
{
    if (pending() || (progress_ && progress_->active())) return false;
    reset();
    identity_ = workspace_.snapshot();
    source_ = text;
    allowNegativeHs_ = SimaiParser::allowNegativeHsEnabled();
    if (!current() || text.isEmpty()) {
        finish(localizedText("hand_order.auto.stale"));
        return false;
    }
    if (begin > end) std::swap(begin, end);
    if (begin < 0 || end > text.size()) return false;
    const int caret = begin == end ? begin : -1;
    if (begin == end) { begin = 0; end = int(text.size()); }
    const auto timing = simai::buildTimingMetadata(workspace_.document());
    const auto difficulty = hand_order::chartDifficulty(workspace_.document(), identity_.activeDifficultyId);
    const auto options = analysis_ ? analysis_->playOptions() : MuriRenderOptions{};
    const auto sequence = sequence_;
    const auto flag = cancellation_ = std::make_shared<std::atomic_bool>(false);
    const auto execution = execution_ = std::make_shared<task::ExecutionControl>();
    message_ = localizedText("hand_order.auto.running");
    if (progress_) {
        token_ = progress_->begin(localizedText("hand_order.analyze"), message_, true);
        progress_->setPausable(true);
        progress_->reportStages(0, QVector<int>(HandOrderWorkflowProgress::stageCount, 0), -1, {});
    }
    emit changed();
    // The destructor cancels and joins this pool before QObject drops queued deliveries.
    worker_.start([this, sequence, text, begin, end, caret, timing, difficulty, options, flag, execution] {
        task::CancellationScope scope(flag, execution);
        HandOrderWorkflowProgress stages;
        QElapsedTimer clock;
        clock.start();
        auto epoch = execution->estimateEpoch();
        int previousPercent = -1;
        const auto report = [&](const Work& update) {
            task::CancellationScope::check();
            if (epoch != execution->estimateEpoch()) {
                epoch = execution->estimateEpoch();
                stages.resetClock(clock.elapsed());
            }
            const auto reading = stages.update(update, clock.elapsed());
            if (reading.percent == previousPercent) return;
            previousPercent = reading.percent;
            QMetaObject::invokeMethod(this, [this, sequence, reading] {
                if (sequence == sequence_ && pending() && progress_ && token_ && progress_->token() == token_)
                    progress_->reportStages(reading.percent, reading.stages, reading.remainingSeconds, {});
            }, Qt::QueuedConnection);
        };
        try {
            task::CancellationScope::check();
            const auto parsed = SimaiParser::validateSyntax(text, timing);
            Edit edit;
            int assigned = 0, skipped = 0;
            const char* message = "hand_order.solve.syntax";
            if (parsed.ok && parsed.annotationErrors.isEmpty()) {
                hand_order::BasicParameters parameters;
                parameters.difficulty = difficulty;
                const auto result = hand_order::optimizeHandOrder(text, parsed, begin, end, parameters, timing, options, {},
                    [&](const Work& update) {
                        if (update.phase != Work::Finished || update.pass != Work::None) report(update);
                    });
                report({Work::ConflictReview, 0, 1});
                edit = verifiedEdit(text, begin, end, caret, timing, parsed, result);
                assigned = int(result.patches.size());
                for (const auto& row : result.rows)
                    if (row.status == QLatin1String("not_found")) ++skipped;
                message = result.error.isEmpty() && result.patches.isEmpty()
                    ? (skipped ? "hand_order.solve.unresolved" : "hand_order.solve.empty") : "hand_order.auto.invalid_output";
                report({Work::Finished, 1, 1});
            }
            QMetaObject::invokeMethod(this, [this, sequence, edit = std::move(edit), message, assigned, skipped]() mutable {
                if (sequence != sequence_ || !pending()) return;
                if (!current()) { finish(localizedText("hand_order.auto.stale")); return; }
                result_ = std::move(edit);
                finish(result_.consumed ? LocalizedText{} : localizedText(message));
                if (sequence != sequence_ || !canApply()) return;
                emit solutionReady();
                if (sequence != sequence_ || result_.consumed) return;
                message_ = skipped ? localizedText("hand_order.solve.partial").arg(assigned).arg(skipped)
                                   : localizedText("hand_order.solve.done").arg(assigned);
                emit changed();
            }, Qt::QueuedConnection);
        } catch (const task::Cancelled&) {
            // The caller already ended this job and invalidated its sequence.
        }
    });
    return true;
}

Edit HandOrderAnalysisService::takeEdit(const QString& text)
{
    if (!canApply() || text != source_) return {};
    auto edit = std::exchange(result_, Edit{});
    source_.clear();
    identity_ = {};
    return edit;
}

} // namespace miacode
