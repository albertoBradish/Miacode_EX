#pragma once

#include "app/services/AnalysisService.h"
#include "app/services/JobProgressService.h"
#include "common/TaskCancellation.h"
#include "editor/SimaiTextEditPolicy.h"
#include <QPointer>
#include <QThreadPool>

namespace miacode {

class HandOrderAnalysisService final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
public:
    explicit HandOrderAnalysisService(ChartWorkspace& workspace, AnalysisService* analysis = nullptr, QObject* parent = nullptr);
    ~HandOrderAnalysisService() override;
    void setJobProgress(JobProgressService* progress);
    bool request(const QString& text, int begin, int end);
    bool pending() const { return bool(cancellation_); }
    bool canApply() const { return result_.consumed && current(); }
    editor::SimaiTextEditResult takeEdit(const QString& text);
    QString message() const { return message_.text(); }
    void retranslate() { emit changed(); }
    void cancel();

signals:
    void changed();
    void solutionReady();

private:
    bool current() const;
    void finish(const LocalizedText& message);
    void reset();
    ChartWorkspace& workspace_;
    AnalysisService* analysis_;
    ChartWorkspaceSnapshot identity_;
    QString source_;
    bool allowNegativeHs_ = false;
    QPointer<JobProgressService> progress_;
    quint64 token_ = 0;
    quint64 sequence_ = 0;
    task::CancellationFlag cancellation_;
    std::shared_ptr<task::ExecutionControl> execution_;
    QThreadPool worker_;
    editor::SimaiTextEditResult result_;
    LocalizedText message_;
};

} // namespace miacode
