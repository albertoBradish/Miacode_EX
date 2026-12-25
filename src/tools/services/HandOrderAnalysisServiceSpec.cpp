#include "app/services/HandOrderAnalysisService.h"
#include "core/chart/parser/HandOrderAnnotationSyntax.h"
#include <QCoreApplication>
#include <QSignalSpy>
#include <QTest>
#include <QTextStream>

using namespace miacode;

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    bool ok = true;
    const auto expect = [&](bool pass, const char* message) {
        QTextStream(pass ? stdout : stderr) << (pass ? "PASS: " : "FAIL: ") << message << '\n';
        ok &= pass;
    };
    ChartWorkspace workspace;
    JobProgressService progress;
    HandOrderAnalysisService service(workspace);
    service.setJobProgress(&progress);
    QSignalSpy ready(&service, &HandOrderAnalysisService::solutionReady);
    const auto chart = [&] {
        return workspace.document().difficulty(workspace.snapshot().activeDifficultyId)->chart;
    };
    const auto wait = [&] { return QTest::qWaitFor([&] { return !service.pending(); }, 10000); };
    const auto apply = [&](QString source) {
        const auto edit = service.takeEdit(source);
        if (!edit.consumed) return QString{};
        const auto& tx = edit.transaction;
        return source.replace(tx.replacementStart, tx.replacementEnd - tx.replacementStart, tx.replacementText);
    };
    workspace.openSource("&inote_5=(160){8}1~l,8,3,4,7,2,5,6,E\n&inote_6=(120){4}2,1,E\n", {}, 5);
    auto source = chart();
    expect(!service.pending() && !service.canApply(), "opening a chart never starts a solve");
    expect(service.request(source, 0, 0) && progress.active() && progress.cancellable()
        && progress.pausable() && progress.stages().size() == 5 && !service.request(source, 0, 0),
        "one solve owns the existing progress view");
    expect(wait() && ready.size() == 1 && service.canApply() && !progress.active(),
        "the worker emits a single ready signal");
    const auto marked = apply(source);
    expect(marked.contains("1~l,") && marked.count('~') == 8 && hand_order::stripAnnotations(marked)
        == hand_order::stripAnnotations(source) && !service.canApply() && apply(source).isEmpty(),
        "preserves manual assignments and delivers only once");
    workspace.replaceActiveDifficultyChart(marked);
    expect(service.request(marked, 0, 0) && wait() && ready.size() == 1 && !service.canApply(),
        "running again leaves the marked chart untouched");
    workspace.replaceActiveDifficultyChart(source);
    const int first = source.indexOf("8,");
    expect(service.request(source, first, first + 1) && wait(), "solve only the selected token");
    const auto selected = apply(source);
    expect(selected.count('~') == 2 && selected.endsWith(source.mid(first + 1)),
        "selection does not change its neighbors");
    service.request(source, 0, 0);
    workspace.replaceActiveDifficultyChart(source + " ");
    workspace.replaceActiveDifficultyChart(source);
    expect(!service.canApply() && !service.pending(), "round-trip edits invalidate the earlier revision");
    service.request(source, 0, 0);
    workspace.selectDifficulty(6);
    expect(!service.pending() && !service.canApply(), "changing difficulty rejects stale work");
    workspace.selectDifficulty(5);
    service.request(source, 0, 0);
    progress.requestPauseToggle();
    progress.requestCancel();
    expect(!service.pending() && !progress.active(), "cancelling a paused solve ends progress");
    workspace.openSource("&inote_5=(160){8}15,37,E\n", {}, 5);
    source = chart();
    expect(service.request(source, 0, 0) && wait() && apply(source).count('~') == 4,
        "compact pairs can expand without changing native notes");
    workspace.openSource("&inote_5=(120){4}1~xyz,5,E\n", {}, 5);
    source = chart();
    expect(service.request(source, 0, 0) && wait() && !service.canApply() && !progress.active(),
        "invalid manual annotations never produce an edit");
    workspace.openSource("&lv_4=11+\n&inote_4=(100){16}2,2,2,2,2,2,2,2,E\n"
        "&lv_5=14\n&inote_5=(100){16}2,2,2,2,2,2,2,2,E\n", {}, 4);
    source = chart();
    expect(service.request(source, 0, 0) && wait() && apply(source).count("2~r") == 8,
        "the worker uses the active Expert level for a relaxed rebound");
    workspace.selectDifficulty(5);
    source = chart();
    expect(service.request(source, 0, 0) && wait() && apply(source).count("2~l") == 4,
        "switching to Master recomputes the same text with the new level");
    return ok ? 0 : 1;
}
