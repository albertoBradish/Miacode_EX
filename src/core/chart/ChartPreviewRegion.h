#pragma once

#include <QString>
#include <QVector>
#include <optional>

class SimaiDocument;
struct SimaiChartGrid;

namespace miacode::chart_preview {

inline constexpr int kDropAlgorithmVersion = 4;

struct MediaRange {
    double startSeconds = 0.0;
    double endSeconds = 0.0;

    bool isValid() const;
    bool operator==(const MediaRange&) const = default;
};

using MediaRanges = QVector<MediaRange>;

struct DropRegions {
    MediaRanges ranges;
    bool malformed = false;
    bool annotated = false;
};

// Ordered, non-overlapping media windows. A single-window consumer uses the last pair.
DropRegions readDropRegions(const SimaiDocument& document, int difficultyId,
    const SimaiChartGrid* parsedGrid = nullptr);
struct DropEdit {
    int begin;
    int end;
    QString replacement;
};
std::optional<DropEdit> planDropEdit(const QString& chart, const SimaiChartGrid& grid,
    const DropRegions& existing, double first, double duration, int anchor, int position,
    std::optional<MediaRange> recommendation = {});

struct TimelineActions {
    std::optional<DropEdit> drop;
    std::optional<DropEdit> vig;
    MediaRange demo;
    double markerSecond = 0.0;
    bool usesSelection = false;
};
TimelineActions planTimelineActions(const SimaiDocument& document, int difficultyId,
    double clickSecond, int anchor, int position);

enum class DropSource { Auto, Manual };

struct DropSelection {
    MediaRange range;
    DropSource source = DropSource::Auto;
    QString inputFingerprint;

    bool operator==(const DropSelection&) const = default;
};

enum class IntroWindowMode { Automatic, FollowDrop, Default };
enum class IntroWindowSource { Explicit, Demo, Drop, Default };

struct IntroWindow {
    MediaRange range;
    IntroWindowSource source = IntroWindowSource::Default;
};

double toMediaSeconds(double chartSeconds, double firstSeconds);
double toChartSeconds(double mediaSeconds, double firstSeconds);
QString dropChartFingerprint(const SimaiDocument& document, int difficultyId);
QString combineDropFingerprints(const QString& chartFingerprint, const QString& audioFingerprint);
QString dropInputFingerprint(const SimaiDocument& document, int difficultyId, const QString& audioFingerprint);

// Legacy single-window metadata. Auto requires a matching current input fingerprint.
std::optional<DropSelection> storedDropSelection(const SimaiDocument& document, int difficultyId);
bool hasManualDropMarker(const SimaiDocument& document, int difficultyId);
std::optional<DropSelection> readDropSelection(const SimaiDocument& document, int difficultyId,
    const QString& currentFingerprint, double mediaDuration);
bool writeDropSelection(SimaiDocument& document, int difficultyId,
    std::optional<DropSelection> selection);
bool writeDemoWindow(SimaiDocument& document, MediaRange range);
MediaRange demoWindow(const SimaiDocument& document, double mediaDuration = 0.0);

IntroWindow resolveIntroWindow(const SimaiDocument& document, int difficultyId,
    std::optional<MediaRange> explicitOverride, IntroWindowMode mode, double mediaDuration);

} // namespace miacode::chart_preview
