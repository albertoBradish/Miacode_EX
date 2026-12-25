#pragma once

#include "core/analysis/ChartStructureAnalysis.h"
#include "core/analysis/HandOrderPressureAdapter.h"

#include <QFileSystemWatcher>
#include <QHash>
#include <QObject>
#include <QThreadPool>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <memory>

namespace miacode {
class ChartWorkspace;
}

namespace miacode::ui {

class ChartStructureModel final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(bool pressureAvailable READ pressureAvailable NOTIFY changed)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(bool dropAvailable READ dropAvailable NOTIFY changed)
    Q_PROPERTY(QVariantList dropRanges READ dropRanges NOTIFY changed)
    Q_PROPERTY(double mediaDuration READ mediaDuration NOTIFY changed)
    Q_PROPERTY(bool determiningDrop READ determiningDrop NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString heatmapStyle READ heatmapStyle WRITE setHeatmapStyle NOTIFY heatmapStyleChanged)

public:
    ChartStructureModel(ChartWorkspace& workspace, QObject* parent = nullptr);
    ~ChartStructureModel() override;

    bool available() const;
    bool pressureAvailable() const;
    bool pending() const;
    bool dropAvailable() const;
    QVariantList dropRanges() const;
    double mediaDuration() const;
    bool determiningDrop() const { return determining_; }
    QString status() const;
    QString heatmapStyle() const { return heatmapStyle_; }
    void setHeatmapStyle(const QString& style);

    chart_preview::MediaRanges effectiveDropsForDifficulty(int difficultyId) const;
    Q_INVOKABLE QVariantMap demoSuggestion(int difficultyId) const;
    std::optional<chart_preview::DropSelection> effectiveDropForDifficulty(int difficultyId) const;
    QString inputFingerprintForDifficulty(int difficultyId) const;
    int activeDifficultyId() const { return input_.difficulty; }
    QString audioFingerprint() const;
    QString inputFingerprint() const;
    void setHandOrderFeaturesEnabled(bool enabled);
    void setPlaying(bool playing);
    void setLowPerformanceMode(bool enabled);
    void setPlaybackDuration(double seconds);

    Q_INVOKABLE QVariantList heatmapSpans(double start, double end) const;
    Q_INVOKABLE QVariantMap pressureAt(double seconds) const;
    Q_INVOKABLE bool canSetDropFromEditorSelection(int difficulty, qulonglong revision, qulonglong generation,
        const QString& text, int start, int end);
    Q_INVOKABLE bool setDropFromEditorSelection(int difficulty, qulonglong revision, qulonglong generation,
        const QString& text, int start, int end);
    Q_INVOKABLE void determineDrop();
    Q_INVOKABLE void cancelAnalysis();

signals:
    void changed();
    void heatmapStyleChanged();
    void editRequested(int begin, int end, const QString& replacement, int difficulty,
        qulonglong revision, qulonglong generation);
    void determinationFeedback(const QString& message);

private:
    QString heatmapStyle_ = QStringLiteral("overlay");
    struct Input {
        quint64 generation = 0;
        quint64 revision = 0;
        int difficulty = 0;
        QString chartPath;
        QString chart;
        simai::SimaiTimingMetadata timing;
        double first = 0.0;
        bool allowNegativeHs = false;
        bool handOrderEnabled = false;
        QString chartFingerprint;
        QString audioPath;
        qint64 audioSize = -1;
        qint64 audioModified = -1;

        bool hasSameContent(const Input& other) const;
    };
    struct Result {
        chart_structure::PressureCurve pressure;
        chart_structure::HandOrderPressureCurve handPressure;
        QVector<chart_structure::DropCandidate> candidates;
        QString fingerprint;
        QString audioHash;
        double audioDuration = 0.0;
        bool audioAvailable = false;
        bool validChart = false;
        bool staleAudio = false;
    };
    struct DropCache {
        SimaiChartGrid grid;
        chart_preview::DropRegions regions;
        QString fingerprint;
        double duration = -1.0;
        quint64 revision = 0;
        bool gridReady = false;
    };
    const DropCache& drops(int difficultyId, bool requireGrid = false) const;
    std::optional<chart_preview::DropEdit> selectionEdit(int difficulty, quint64 revision,
        quint64 generation, const QString& text, int start, int end) const;
    bool requestEdit(const chart_preview::DropEdit& edit);
    void applyRecommendation();

    void refresh(bool audioChanged = false);
    void schedule();
    void run();
    void stopCurrentTask();
    static Result calculate(const Input& input, const QString& cacheRoot, const std::atomic_bool& cancelled);
    void acceptResult(const Input& input, quint64 sequence, Result result);
    void updateWatches();

    ChartWorkspace& workspace_;
    Input input_;
    std::optional<Result> result_;
    mutable QHash<int, DropCache> dropCache_;
    bool determining_ = false;
    QThreadPool pool_;
    QTimer debounce_;
    QFileSystemWatcher watcher_;
    std::shared_ptr<std::atomic_bool> cancellation_;
    quint64 sequence_ = 0;
    double playbackDuration_ = 0.0;
    bool handOrderEnabled_ = false;
    bool playing_ = false;
    bool lowPerformanceMode_ = false;
    bool cancelled_ = false;
};

} // namespace miacode::ui
