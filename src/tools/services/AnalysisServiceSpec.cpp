#include "app/services/AnalysisService.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QTextStream>
#include <QTimer>

namespace {

bool expect(bool condition, const QString& message, QTextStream& out)
{
    if (!condition) out << "FAIL: " << message << Qt::endl;
    return condition;
}

QString sourceText()
{
    return QStringLiteral(
        "&first=1.25\n"
        "&lv_5=12\n"
        "&inote_5=(120){4}1,2,\n");
}

bool verifyRevisionStampedAnalysis(QTextStream& out)
{
    miacode::ChartWorkspace workspace;
    const auto opened = workspace.openSource(sourceText());
    const auto first = miacode::AnalysisService::analyze(workspace);
    bool ok = expect(opened.accepted && first.available && first.revision == opened.revision
                         && first.difficultyId == 5 && first.validation.ok
                         && !first.noteMarkers.isEmpty() && !first.noteMarkerSignature.isEmpty(),
                     QStringLiteral("analysis is derived from one identified workspace snapshot"), out);

    const auto edited = workspace.replaceActiveDifficultyChart(QStringLiteral("(120){4}3,"));
    const auto second = miacode::AnalysisService::analyze(workspace);
    ok &= expect(edited.accepted && second.available && second.revision == edited.revision
                     && second.revision != first.revision
                     && second.noteMarkerSignature != first.noteMarkerSignature,
                 QStringLiteral("a newer workspace revision yields a distinguishable analysis snapshot"), out);
    return ok;
}

bool verifyHandOrderOnlyEditInvalidatesPreview(QTextStream& out)
{
    miacode::ChartWorkspace workspace;
    workspace.openSource(QStringLiteral("&lv_5=12\n&inote_5=(120){4}1-5[4:1]~[head=l;track=0:l|0.5:r],\n"));
    const auto leftThenRight = miacode::AnalysisService::analyze(workspace);
    workspace.replaceActiveDifficultyChart(
        QStringLiteral("(120){4}1-5[4:1]~[head=l;track=0:r|0.5:l],"));
    const auto rightThenLeft = miacode::AnalysisService::analyze(workspace);
    return expect(leftThenRight.available && rightThenLeft.available
                      && leftThenRight.noteMarkers.size() == rightThenLeft.noteMarkers.size()
                      && leftThenRight.noteMarkerSignature != rightThenLeft.noteMarkerSignature
                      && leftThenRight.noteMarkers.constFirst().second
                          == rightThenLeft.noteMarkers.constFirst().second,
                  QStringLiteral("annotation-only edits refresh preview marker identity without changing time"), out);
}

bool verifyProductionPublicationDropsStaleWork(QTextStream& out)
{
    miacode::ChartWorkspace workspace;
    miacode::AnalysisService service(workspace);
    QVector<miacode::AnalysisSnapshot> publications;
    QObject::connect(
        &service, &miacode::AnalysisService::snapshotChanged,
        &service, [&] { publications.append(service.snapshot()); });

    const auto opened = workspace.openSource(sourceText());
    const auto edited = workspace.replaceActiveDifficultyChart(QStringLiteral("(120){4}3,"));
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(
        &service, &miacode::AnalysisService::analysisReady,
        &loop, [&](int difficultyId, quint64 revision) {
            if (difficultyId == 5 && revision == edited.revision) loop.quit();
        });
    timeout.start(10000);
    loop.exec();

    const miacode::AnalysisSnapshot current = service.snapshot();
    bool oldAvailable = false;
    bool openedPending = false;
    bool editedPending = false;
    for (const auto& publication : publications) {
        openedPending = openedPending
            || (publication.revision == opened.revision && publication.pending
                && !publication.available);
        editedPending = editedPending
            || (publication.revision == edited.revision && publication.pending
                && !publication.available);
        oldAvailable = oldAvailable
            || (publication.revision == opened.revision && publication.available);
    }
    return expect(opened.accepted && edited.accepted && openedPending && editedPending,
                  QStringLiteral("each workspace identity atomically publishes pending before analysis"), out)
        && expect(!oldAvailable,
                  QStringLiteral("a completed old worker never publishes after a newer identity is requested"), out)
        && expect(current.available && !current.pending && current.difficultyId == 5
                      && current.revision == edited.revision && !current.noteMarkers.isEmpty()
                      && !current.noteMarkerSignature.isEmpty(),
                  QStringLiteral("the latest identity publishes validation, markers, Muri, and static references as one available snapshot"), out);
}

bool verifyPlayAnalysisUsesCurrentProfileAndChart(QTextStream& out)
{
    miacode::ChartWorkspace workspace;
    miacode::AnalysisService service(workspace);
    MuriRenderOptions settings;
    settings.renderMode = RenderMode::SimulatedPlay;
    service.setMuriParameters(settings, -1.0);
    workspace.openSource(QStringLiteral("&first=1.25\n&lv_5=12\n&inote_5=(120){16}8h[4:1]~l,2~r,E\n"));
    const auto edited = workspace.replaceActiveDifficultyChart(QStringLiteral("(120){16}8h[4:1]~l,2~l,E"));
    settings.playProfile.standingDistanceCm = 42;
    service.setMuriParameters(settings, -1.0);
    const auto generation = service.playSnapshot().generation;
    QEventLoop loop;
    bool stale = false;
    QObject::connect(&service, &miacode::AnalysisService::playSnapshotChanged, &loop, [&] {
        const auto& result = service.playSnapshot();
        if (!result.pending) {
            stale |= result.generation != generation || result.revision != edited.revision;
            loop.quit();
        }
    });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    const auto& current = service.playSnapshot();
    const auto& parsed = service.parsedSnapshot();
    const auto& markers = parsed.parseResult.noteMarkers;
    const auto& shifted = parsed.previewState.shiftedNoteMarkers;
    // A simulated hand may start reaching before the note is due. Check both
    // the exact note timestamp and the offset of the actual contact interval.
    using namespace miacode::hand_order;
    const auto reference = HandPlaySimulation(markers, settings, true, PlayScope::FullChart).detectIssues(markers);
    bool found = false;
    for (const auto& issue : current.issues) {
        if (issue.kind != PlayIssueKind::Occupied || issue.source != 1 || issue.handMask != 1) continue;
        for (const auto& cue : reference) {
            if (cue.kind != issue.kind || cue.source != issue.source || cue.handMask != issue.handMask) continue;
            found |= qAbs(issue.second - cue.second - 1.25) < 0.001
                && qAbs(issue.endSecond - cue.endSecond - 1.25) < 0.001;
        }
    }
    bool ok = expect(current.enabled && !current.pending && !stale && found && shifted.size() == 2
        && qAbs(shifted.at(1).second - 1.375) < 0.001 && current.revision == edited.revision
        && current.generation == generation,
        QStringLiteral("play diagnostics publish the last settings and chart identity at the offset-adjusted time"), out);
    if (!ok) {
        out << "play enabled=" << current.enabled << " pending=" << current.pending << " stale=" << stale
            << " generation=" << current.generation << " expected=" << generation << Qt::endl;
        for (const auto& issue : current.issues)
            out << "issue=" << int(issue.kind) << " at " << issue.second << " end=" << issue.endSecond
                << " judge=" << issue.judgeSecond << " source=" << issue.source << Qt::endl;
    }
    settings.renderMode = RenderMode::Native;
    service.setMuriParameters(settings, -1.0);
    ok &= expect(!service.playSnapshot().enabled && service.playSnapshot().issues.isEmpty(),
        QStringLiteral("leaving simulated play clears its diagnostic rows"), out);
    return ok;
}

}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTextStream out(stderr);
    if (!verifyRevisionStampedAnalysis(out)
        || !verifyHandOrderOnlyEditInvalidatesPreview(out)
        || !verifyProductionPublicationDropsStaleWork(out)
        || !verifyPlayAnalysisUsesCurrentProfileAndChart(out)) return 1;
    QTextStream result(stdout);
    result << "Analysis service checks passed." << Qt::endl;
    return 0;
}
