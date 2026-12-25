#include "core/analysis/hand_order/PatternHandOrderOptimization.h"
#include "core/analysis/hand_order/CombinedHandOrder.h"
#include "core/chart/parser/HandOrderAnnotationSyntax.h"
#include "core/chart/model/HandOrderHoldLock.h"
#include "core/chart/transform/BasicHandOrderLayout.h"
#include "core/chart/transform/HandOrderInteraction.h"
#include "common/TaskCancellation.h"
#include "core/chart/transform/HandOrderScreenSplit.h"
#include <QCoreApplication>
#include <cmath>
#include <QTextStream>

using namespace miacode::hand_order;
QString apply(QString text, const QVector<miacode::chart_transform::HandOrderEditPlan::Patch>& patches) {
    for (int i = patches.size() - 1; i >= 0; --i) { const auto& p = patches[i]; text.replace(p.start, p.end - p.start, p.text); }
    return text;
}
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv); bool ok = true;
    const auto expect = [&](bool pass, const char* message) { ok &= pass; QTextStream(pass ? stdout : stderr) << (pass ? "PASS " : "FAIL ") << message << '\n'; };
    const auto scan = [&](const QString& text) { return optimizeHandOrderPatterns(text, SimaiParser::validateSyntax(text), 0, text.size()); };
    const auto prioritized = [](const QString& text) {
        return recognizeHandOrderPatterns(text, SimaiParser::validateSyntax(text), 0, text.size(),
            PatternRecognitionMode::Prioritized);
    };
    for (const auto& text : {QString("(150){8}1,1/5,5,1/5,1,1/5,"),
                             QString("(150){8}8,4/8,4,4/8,8,4/8,"),
                             QString("(150){8}2,1/5,6,5/1,2,1/5,")}) {
        const auto groups = prioritized(text);
        bool followsSides = groups.size() == 1 && groups.first().preferred >= 0;
        if (followsSides) for (const auto& note : groups.first().variants.at(groups.first().preferred).markers)
            followsSides &= note.handOrderHead == (note.lane >= 5 ? HandOrderHand::Left : HandOrderHand::Right);
        expect(followsSides, "single strikes between opposite Eachs follow the nearby hand across side changes");
    }
    const auto lockedEach = prioritized("(150){8}7h[1:1]~l,1/5,");
    expect(lockedEach.isEmpty(), "a Hold cannot force both sides of an opposite-button Each onto the free hand");
    const auto followingKey = prioritized("(150){8}2,1/5,5,4/8,");
    expect(followingKey.size() == 1 && followingKey.first().registryId == "T22"
        && std::any_of(followingKey.first().variants.cbegin(), followingKey.first().variants.cend(),
            [](const auto& variant) { return variant.choiceKey == "anchor_axis"; }),
        "the following single can share an Each key and a fixed-axis alternative remains available");
    const auto jacks = prioritized("(150){16}1/5,1/5,1/5,{4}1/5,1/5,");
    expect(jacks.size() > 1 && jacks.first().registryId == "T16"
        && jacks.first().variants.first().markers.size() == 8,
        "a fast double jack ends before the first slow interval");
    const auto recompute = [](const QString& text, int begin, bool overwrite) {
        BasicParameters parameters;
        parameters.overwriteExisting = overwrite;
        parameters.counterfactualBudget = 0;
        return optimizeHandOrder(text, SimaiParser::validateSyntax(text), begin, text.size(), parameters, {});
    };
    const auto layout = [](const QString& source) {
        return miacode::chart_transform::basicHandOrderLayoutInSelection(source, 0, 0);
    };
    const auto oneClick = [](const QString& text) {
        return optimizeHandOrder(text, SimaiParser::validateSyntax(text), 0, text.size(), {}, {});
    };
    // Synthetic phrases only. Check both hands and the full launch/trace
    // relationship; high simulated grades alone do not guarantee either.
    const auto phrase = [&](const QString& expected, const char* label) {
        const auto plain = stripAnnotations(expected);
        const auto result = oneClick(plain);
        const auto actual = apply(plain, result.patches);
        if (actual != expected) QTextStream(stderr) << label << ": " << actual << Qt::endl;
        expect(result.error.isEmpty() && actual == expected && oneClick(actual).patches.isEmpty(), label);
    };
    phrase("(175){4}2-6[4:1]~[head=r;track=0:r|0.5:l]/6-2[4:1]~[head=l;track=0:l|0.5:r],2~r/6~l,,,",
        "opposing diameters meet once even when their segments are collinear");
    phrase("(140){4}1-5-1[2:2]~[head=r;track=0:r|0.25:l|0.75:r]/"
        "8-4-8[2:2]~[head=l;track=0:l|0.25:r|0.75:l],1~r/8~l,,,,,",
        "both hands return to their own exits after two exchanges");
    phrase("(150){4}2-6-2-6-2[1:1]~[head=r;track=0:r|0.125:l|0.375:r|0.625:l|0.875:r]/"
        "7-3-7-3-7[1:1]~[head=l;track=0:l|0.125:r|0.375:l|0.625:r|0.875:l],,,,",
        "repeated crossings retain every exchange in time order");
    phrase("(120){4}2-6-2-6-2[1:1]~[head=r;track=0:r|0.25:l|0.5:r|0.75:l],,,,,,",
        "long returning strokes can change hands at consecutive turns");
    phrase("(120){4}2-6-2-6-2[1:1]~[head=r;track=0:r]/8h[1:2]~l,,,,,,",
        "a long outside Hold keeps its hand out of a returning slide");
    phrase("(184){8}7x-4[8:1]~[head=l;track=0:l],5~r,4x~l,3~r,",
        "a short diagonal lands on its own tap between the opposite hand's strikes");
    phrase("(184){8}2-5[8:1]~[head=r;track=0:r],4~l,5~r,6~l,",
        "the mirrored landing applies to an ordinary tap");
    phrase("(108){8}8~l,8-3[8:1]~[head=l;track=0:r],8~l,,1~r,1<6[8:1]~[head=r;track=0:l],"
        "1~r,,2~r,2>5[8:1]~[head=r;track=0:r],2~r,",
        "the wrist returning from a straight exit can play the next rebound");
    phrase("(108){8}1~r,1-6[8:1]~[head=r;track=0:l],1~r,,8~l,8>3[8:1]~[head=l;track=0:r],"
        "8~l,,7~l,7<4[8:1]~[head=l;track=0:l],7~l,",
        "mirroring a return also mirrors the free hand on the following arc");
    {
        for (const QString& text : {QString("(180){4}1>4-7[4:1]*>4-8[4:1],,,,"),
                                   QString("(180){4}1>4-8[4:1]*>4-7[4:1],,,,"),
                                   QString("(180){4}8<5-1[4:1]*<5-2[4:1],,,,")}) {
            const auto result = oneClick(text);
            const auto output = apply(text, result.patches);
            const auto notes = SimaiParser::validateSyntax(output).noteMarkers;
            bool shared = notes.size() == 2 && !result.confirmedConflictNotes && oneClick(output).patches.isEmpty();
            if (shared) {
                const int branch = notes.first().handOrderTrackStops.size() == 2 ? 0 : 1;
                const auto& fork = notes.at(branch);
                const auto& stops = fork.handOrderTrackStops;
                const auto& initial = notes.at(1 - branch).handOrderTrackStops;
                shared = initial.size() == 1 && stops.size() == 2 && stops.first().hand == initial.first().hand
                    && stops.last().hand != stops.first().hand
                    && (fork.endLane == 7 ? stops.last().hand == HandOrderHand::Left
                        : fork.endLane == 2 && stops.last().hand == HandOrderHand::Right)
                    && std::abs(fork.slideTraceSecond + stops.last().progress * (fork.endSecond - fork.slideTraceSecond)
                        - fork.slideSegmentShootSeconds.value(1)) < 1e-8;
            }
            expect(shared, "a fork uses the same stem and ordered exits in either source order or mirror");
        }
        const QString curved = "(120){4}1p4[8:1]/8q5[8:1],1/8,,,";
        const auto split = miacode::chart_transform::screenSplitHandOrderInSelection(curved, 0, curved.size());
        expect(split.diagnostics.isEmpty() && apply(curved, oneClick(curved).patches) == split.replacement,
            "the geometric editor and automatic planner agree exactly on both curved crossings");
        for (const QString& prefix : {QString("(120){4}1~r/5~l/3,,,,"), QString("(120){4}1h[4:3]~r/5h[4:3]~l,3,,,,")}) {
            const QString mixed = prefix + "2-6-2-6-2[1:1],,,,,,";
            const auto result = oneClick(mixed);
            expect(result.error.isEmpty() && apply(mixed, result.patches)
                == prefix + "2-6-2-6-2[1:1]~[head=r;track=0:r|0.25:l|0.5:r|0.75:l],,,,,,",
                "a locked third contact stays unresolved without disabling later handoffs");
        }
        const QString reserved = "(120){4}1-5[4:1],1~r,1~r,,";
        expect(apply(reserved, oneClick(reserved).patches)
            == "(120){4}1-5[4:1]~[head=r;track=0:r|0.5:l],1~r,1~r,,",
            "an explicit return to the launch key can require the free hand to take the second half");
        const QString locked = "(120){4}2-6-2-6-2[1:1]~[head=l;track=0:r|0.15:l|0.57:r|0.84:l],,,,,,";
        expect(oneClick(locked + "3,").patches.size() == 1
            && apply(locked + "3,", oneClick(locked + "3,").patches).startsWith(locked),
            "an existing irregular sequence is byte-stable when a later strike is assigned");
    }
    phrase("(180){16}3~r,4~l,3~r,2~l,3~r,,5~l,4~r,5~l,6~r,5~l,,",
        "a returning axis stays with one hand through both directions of a turn");
    phrase("(150){4}4~r/8-2[8:1]~[head=l;track=0:l],4~r/8-6[8:1]~[head=l;track=0:l],"
        "4~r/8-2[8:1]~[head=l;track=0:l],4~r/8-6[8:1]~[head=l;track=0:l],4~r/8~l,",
        "unchanged companion chords keep the same tracing hand across alternating exits");
    phrase("(150){4}5~l/1-7[8:1]~[head=r;track=0:r],5~l/1-3[8:1]~[head=r;track=0:r],"
        "5~l/1-7[8:1]~[head=r;track=0:r],5~l/1-3[8:1]~[head=r;track=0:r],5~l/1~r,",
        "mirroring a fixed chord mirrors its tracing hand");
    phrase("(108){8}2>5[8:1]~[head=r;track=0:r],2~r,2<7[8:1]~[head=l;track=0:l],2~l,"
        "6>3[8:1]~[head=r;track=0:r],6~r,6<1[8:1]~[head=l;track=0:l],6~l,",
        "paired arcs keep the rebound separate from the outgoing trace");
    phrase("(169){4}6-3[8:1]~[head=r;track=0:r]/7-2[8:1]~[head=l;track=0:l],6~r/7~l,,,"
        "2-7[8:1]~[head=r;track=0:r]/3-6[8:1]~[head=l;track=0:l],2~r/3~l,",
        "the outside arm reaches the upper of two parallel rails in either direction");
    phrase("(157){4}4-8[8:1]~[head=r;track=0:r|0.5:l]/5-1[8:1]~[head=l;track=0:l|0.5:r],4~r/5~l,",
        "simultaneous symmetric crossings use the exact half-way boundary");
    phrase("(150){4}1-4[8:1]*-6[8:1]~[head=r;branch0=0:r;branch1=0:l],",
        "two branches at a common star fan out to their respective sides");
    {
        const QString tiny = "(180){4}4-8[32:1]/5-1[32:1],4/5,";
        const auto result = oneClick(tiny);
        const auto notes = SimaiParser::validateSyntax(apply(tiny, result.patches)).noteMarkers;
        expect(result.error.isEmpty() && notes.size() == 4 && notes.first().handOrderTrackStops.size() == 1
            && notes.at(1).handOrderTrackStops.size() == 1,
            "a crossing too short to cover both sides does not invent a handoff");
    }
    {
        for (const auto& text : {QString("(150){4}B1/E1/A1,"), QString("(150){4}B1/E1/A1/B2/E2/B8/5bx,")}) {
            const auto result = oneClick(text);
            const auto output = apply(text, result.patches);
            const auto notes = SimaiParser::validateSyntax(output).noteMarkers;
            const auto touch = std::find_if(notes.cbegin(), notes.cend(), [](const auto& n) {
                return n.type == "touch";
            });
            const bool complete = touch != notes.cend() && result.error.isEmpty()
                && result.patches.size() == notes.size() && result.auditedObjects == notes.size()
                && !result.confirmedConflictNotes && oneClick(output).patches.isEmpty()
                && std::all_of(notes.cbegin(), notes.cend(), [&](const auto& n) {
                    return (n.handOrderHead == touch->handOrderHead) == (n.type == "touch");
                });
            if (!complete) QTextStream(stderr) << "touch cluster: " << output
                << " conflicts=" << result.confirmedConflictNotes << Qt::endl;
            expect(complete, "a compact Touch chord leaves the other hand free for an outside button");
        }
    }
    phrase("(110){16}8-4[8:1]~[head=l;track=0:l],8~l,8-5[8:1]~[head=l;track=0:r],,,,,,"
        "1-5[8:1]~[head=l;track=0:r],1~l,1-4[8:1]~[head=l;track=0:l],",
        "the hand free at slide release plays the next same-key burst");
    phrase("(110){4}1-5[8:1]~[head=r;track=0:r],7-3[8:1]~[head=l;track=0:l],"
        "8-4[8:1]~[head=r;track=0:l],2-6[8:1]~[head=r;track=0:r],",
        "a neighboring star and a simultaneous slide departure use separate hands");
    {
        const QString outer = "(216){8}4b/8b,4v6[16:1]/8v2[16:1],,,,4/8,";
        const auto result = oneClick(outer);
        const auto output = apply(outer, result.patches);
        const auto notes = SimaiParser::validateSyntax(output).noteMarkers;
        const bool verified = result.error.isEmpty() && notes.size() == 6 && result.auditedObjects == 6
            && !result.confirmedConflictNotes && oneClick(output).patches.isEmpty();
        if (!verified) QTextStream(stderr) << "short V pair: " << output << Qt::endl;
        expect(verified, "replay checks the center contacts of a very short pair of V slides");
        for (const QString& prefix : {QString("(216){8}1~r/5~l/3,,,,,,,,,,,,,,,,"),
                                     QString("(216){8}1h[4:3]~r/5h[4:3]~l,,3,,,,,,,,,,,,,,")}) {
            for (const QString& pair : {QString("4b/8b,4v6[16:1]/8v2[16:1],,,,4/8,"),
                                        QString("5b/1b,5v3[16:1]/1v7[16:1],,,,5/1,")}) {
                const auto mixed = prefix + pair;
                const auto recovered = oneClick(mixed);
                const auto edited = apply(mixed, recovered.patches);
                expect(recovered.error.isEmpty() && edited.startsWith(prefix) && recovered.patches.size() == 6
                    && !recovered.conflictReviewLimited && !recovered.confirmedConflictNotes
                    && !edited.contains('|') && oneClick(edited).patches.isEmpty(),
                    "an unresolved third contact does not suppress replay repair of later mirrored crossings");
            }
        }
        const QString locked = "(216){8}4v6[16:1]~[head=r;track=0:r|0.5:l]/8v2[16:1]~[head=l;track=0:l|0.5:r],";
        expect(oneClick(locked).patches.isEmpty(), "a failed replay cannot remove a hand-authored exchange");
    }
    {
        const QString source = "(180){4}5<4[4:14]~[head=l;track=0:l],,,,,,,,"
            "B1/E1/A1/C1h[2:1]~r/B8/A8,";
        const auto result = oneClick(source);
        const auto output = apply(source, result.patches);
        const bool complete = result.error.isEmpty() && result.auditedObjects == 7
            && result.patches.size() == 5 && !result.confirmedConflictNotes
            && output.endsWith("B1~l/E1~l/A1~l/C1h[2:1]~r/B8~l/A8~l,");
        if (!complete) QTextStream(stderr) << "moving touch group: " << output
            << " audited=" << result.auditedObjects << " conflicts=" << result.confirmedConflictNotes << Qt::endl;
        expect(complete, "a tracing palm brushes a nearby Touch cluster while the other hand holds C");
    }
    {
        const QString source = "(190){2}2xh[4:1]/6xh[4:1],B1/C1f/E1/A1/E2/A2/E3/A3/B4/E4/A4/B5/E5/A5/E6/A6/E7/A7/B8/E8/A8,";
        const auto result = oneClick(source);
        const auto output = apply(source, result.patches);
        const auto notes = SimaiParser::validateSyntax(output).noteMarkers;
        expect(result.error.isEmpty() && notes.size() == 23 && result.auditedObjects == 23
            && !result.confirmedConflictNotes && oneClick(output).patches.isEmpty(),
            "a large Touch group can be swept by two moving palms");
    }
    {
        const QString source = "(210){4}B7/3,B7/3,C1fh[8:3]/B7/3,B7/3,B7/3,B7/3,";
        const auto result = oneClick(source);
        const auto output = apply(source, result.patches);
        const bool good = result.error.isEmpty() && result.auditedObjects == 13 && !result.confirmedConflictNotes
            && output.count("B7~l/3~r") == 6 && output.contains("C1fh[8:3]~l/");
        if (!good) QTextStream(stderr) << "combined touch hold: " << output << Qt::endl;
        expect(good, "a nearby Touch shares a held palm only after physical verification");
    }
    {
        const QString source = "(200){16}1-5[32:1],,,,8-4[32:1],,,2-5[32:1],,,7-4[32:1],,,";
        const auto result = oneClick(source);
        expect(result.error.isEmpty() && result.auditedObjects == 4 && !result.confirmedConflictNotes,
            "a very short line is finished in its original Perfect window at a reachable speed");
    }
    phrase("(175){16}2~r,2~r,4~l,,7~l,7~l,5~r,,3~r,3~r,4~l,,6~l,6~l,5~r,,",
        "isolated two-hit jacks prepare their third strike on the free hand");
    phrase("(180){16}2~r,2~r,6~l,6~l,4~r,4~r,8~l,8~l,2~r,1~l,3~r,7~l,",
        "a run of alternating doubles releases into a single-hit interaction");
    phrase("(176){16}6~l,4~r,6~l,4~r,6~l,,2~r,4~l,2~r,4~l,2~r,,",
        "a rest resets the starting hand of a new five-hit interaction");
    phrase("(168){4}5~l/3<6[4:1]~[head=r;track=0:l],3h[4:1]~r,,,",
        "outside hold and simultaneous inside launch keep separate hands");
    phrase("(166){4}1-4[8:1]~[head=r;track=0:r],1<6[4:1]~[head=r;track=0:l],"
        "6>3[4:1]~[head=r;track=0:l],3V17[4:1]~[head=r;track=0:l],1h[4:1]~r,",
        "one hand taps stars while the other continues a connected path");
    phrase("(174){4}8-5[8:1]~[head=l;track=0:l],8>3[4:1]~[head=l;track=0:r],"
        "3<6[4:1]~[head=l;track=0:r],6V83[4:1]~[head=l;track=0:r],8h[4:1]~l,",
        "mirroring the launch chain reverses the roles without a discontinuity");
    phrase("(178){16}3-6[8:1]~[head=r;track=0:l]/7-2[8:1]~[head=l;track=0:r],"
        "2~r/6~l,1~r/5~l,4~l/8~r,3~l/7~r,",
        "parallel sweeps follow their lanes through the seam and pass both slides to the arriving hands");
    phrase("(178){4}5<8[8:1]~[head=l;track=0:l],3~r/5>2[8:1]~[head=l;track=0:r],"
        "7~l/5-8[8:1]~[head=r;track=0:l],3~r/5-2[8:1]~[head=l;track=0:r],"
        "7~l/5-1[8:1]~[head=r;track=0:l],1~r/5~l,",
        "repeated origin with alternating companion lanes passes the launch back and forth");
    {
        const QString source = "(180){16}1~l,5~r,1,5,1,5,,,{8}7h[4:1]~l/2,3,4,,C~w,";
        const auto result = oneClick(source);
        const auto annotated = apply(source, result.patches);
        const auto replay = oneClick(annotated);
        expect(result.error.isEmpty() && annotated.startsWith("(180){16}1~l,5~r,")
            && annotated.endsWith("7h[4:1]~l/2~r,3~r,4~r,,C~w,") && replay.error.isEmpty()
            && replay.patches.isEmpty() && stripAnnotations(annotated) == stripAnnotations(source),
            "one click preserves manual labels and either-hand syntax, including on a second run");
    }
    {
        const QString source = "(180){4}2h[1:1]~r/6h[1:1]~l,4,,,,7,";
        const auto result = oneClick(source);
        expect(result.error.isEmpty() && apply(source, result.patches) == "(180){4}2h[1:1]~r/6h[1:1]~l,4,,,,7~l,",
            "a third contact during two locked Holds stays unassigned without losing the next phrase");
    }
    {
        const QString source = "(180){4}7h[1:1]~l,1/5,,4,,,3,";
        const auto result = oneClick(source);
        const auto notes = SimaiParser::validateSyntax(apply(source, result.patches)).noteMarkers;
        expect(result.error.isEmpty() && notes.size() == 5
            && (notes.at(1).handOrderHead == HandOrderHand::Right) != (notes.at(2).handOrderHead == HandOrderHand::Right)
            && respectsHoldLocks(notes, notes) && notes.last().handOrderHead != HandOrderHand::Unspecified,
            "one free hand cannot take both opposite buttons at the same instant");
    }
    {
        const QString shared = "(180){8}3>1[8:1]/7>1[8:1],3h[8:1]/7h[8:1],,,,";
        const auto result = oneClick(shared);
        const auto output = apply(shared, result.patches);
        const auto notes = SimaiParser::validateSyntax(output).noteMarkers;
        const bool complete = notes.size() == 4 && result.patches.size() == 4
            && notes.at(0).handOrderTrackStops.value(0).hand == notes.at(2).handOrderHead
            && notes.at(1).handOrderTrackStops.value(0).hand == notes.at(3).handOrderHead
            && !respectsHoldLocks(notes, notes) && result.auditedObjects == 4
            && result.confirmedConflictNotes == 0 && oneClick(output).patches.isEmpty();
        if (!complete) QTextStream(stderr) << output << " conflicts=" << result.confirmedConflictNotes << '\n';
        expect(complete, "only verified same-key Hold tails can launch both Slides without moving a held hand");
        for (const auto& wrong : {QString("(180){8}3>1[8:1]/7>1[8:1],2h[8:1]~r/6h[8:1]~l,,,,"),
                                  QString("(180){8}3>1[8:1]/7>1[8:1],3h[8:2]~r/7h[8:2]~l,,,,")}) {
            const auto blocked = oneClick(wrong);
            expect(blocked.error.isEmpty() && blocked.patches.isEmpty(),
                "a different key or a still-active Hold cannot launch a Slide");
        }
    }
    {
        const QString shared = "(128){1}C1h[1:1]/B4f/8h[8:15],";
        const auto result = oneClick(shared);
        const auto output = apply(shared, result.patches);
        const bool complete = output == "(128){1}C1h[1:1]~r/B4f~r/8h[8:15]~l,"
            && result.patches.size() == 3 && result.auditedObjects == 3 && result.confirmedConflictNotes == 0;
        if (!complete) QTextStream(stderr) << output << " audited=" << result.auditedObjects
            << " conflicts=" << result.confirmedConflictNotes << '\n';
        expect(complete, "one palm can hold C and hit a neighboring B while the opposite button is held");
        const QString distant = "(180){1}A2h[1:2]~r/A6h[1:2]/7h[1:2]~l,";
        const auto blocked = oneClick(distant);
        expect(blocked.error.isEmpty() && blocked.patches.isEmpty(),
            "opposite screen sensors cannot share a palm while both hands are held");
    }
    {
        const QString source = "(182){16}1,5,2,6,3,7,4,8,,1-5[8:1],,,,1/7,";
        const auto parsed = SimaiParser::validateSyntax(source);
        MuriRenderOptions slow;
        slow.playProfile.ratingTier = 0;
        slow.playProfile.heightCm = 120;
        slow.playProfile.preferButtons = false;
        slow.playTapFlowSpeed = 10.0;
        int last = -1;
        bool monotonic = true;
        const auto result = optimizeHandOrder(source, parsed, 0, source.size(), {}, {}, slow, {}, [&](const auto& step) {
            if (step.phase != HandOrderProgress::Decisions) return;
            monotonic &= step.completed >= last && step.completed <= step.total;
            last = step.completed;
        });
        expect(!result.patches.isEmpty() && apply(source, result.patches) == apply(source, oneClick(source).patches)
            && monotonic && last > 0, "preview preferences do not change the route and search reports monotonic progress");
        bool cancelled = false;
        try {
            const auto flag = std::make_shared<std::atomic_bool>(false);
            miacode::task::CancellationScope scope(flag);
            optimizeHandOrder(source, parsed, 0, source.size(), {}, {}, {}, {}, [&](const auto& step) {
                if (step.phase == HandOrderProgress::Decisions) flag->store(true);
            });
        } catch (const miacode::task::Cancelled&) {
            cancelled = true;
        }
        expect(cancelled, "cancelling a route search never returns a partial edit");
    }
    {
        const QString source = "(120){4}1-5[8:1]/7-4[8:1],";
        const auto result = optimizeHandOrder(source, SimaiParser::validateSyntax(source), 0, source.indexOf('/'), {}, {});
        expect(result.error.isEmpty() && result.patches.size() == 1
            && !result.patches.first().text.contains('|') && apply(source, result.patches).endsWith("/7-4[8:1],"),
            "a selected crossing cannot exchange hands with an unchanged outside branch");
    }
    for (const auto& source : {QString("(185){16}2,6,2,6,3,3,{32}4,5,6,7,8,1,"),
                               QString("(185){16}7,3,7,3,6,6,{32}5,4,3,2,1,8,")}) {
        const auto result = oneClick(source);
        const auto out = apply(source, result.patches);
        const auto notes = SimaiParser::validateSyntax(out).noteMarkers;
        bool connected = result.error.isEmpty() && notes.size() == 12 && result.patches.size() == 12;
        for (int i = 1; connected && i < 4; ++i)
            connected &= notes.at(i).handOrderHead != notes.at(i - 1).handOrderHead;
        if (connected) connected &= notes.at(4).handOrderHead != notes.at(5).handOrderHead;
        for (int i = 6; connected && i < 12; ++i)
            connected &= notes.at(i).handOrderHead == notes.at(5).handOrderHead;
        if (!connected) QTextStream(stderr) << out << '\n';
        expect(connected, "a rapid jack changes hand at the start of a continuous mirrored button sweep");
    }
    {
        const QString source = "(200){16}1,5,2,6,3,7,4,8,,,,,,,,,1,5,2,6,3,7,4,8,";
        const auto result = oneClick(source);
        const auto out = apply(source, result.patches);
        const auto notes = SimaiParser::validateSyntax(out).noteMarkers;
        bool stable = notes.size() == 16 && result.patches.size() == 16 && result.error.isEmpty();
        for (int i = 0; stable && i < 8; ++i)
            stable &= notes.at(i).handOrderHead == notes.at(i + 8).handOrderHead;
        expect(stable && apply(source, oneClick(source).patches) == out,
            "repeated steering gestures have consistent and deterministic entry hands");
    }
    {
        const QString source = "(150){4}1-5[8:1],1/7,";
        const auto result = oneClick(source);
        const auto notes = SimaiParser::validateSyntax(apply(source, result.patches)).noteMarkers;
        expect(result.error.isEmpty() && result.patches.size() == 3 && notes.size() == 3
            && notes.at(0).handOrderTrackStops.value(0).hand == notes.at(1).handOrderHead
            && notes.at(1).handOrderHead != notes.at(2).handOrderHead,
            "launch and matching button share one hand while the opposite hand takes the other button");
    }
    const auto fullDefaults = [&](const QString& expected, const char* label, bool layoutMustMatch = true) {
        const QString source = stripAnnotations(expected);
        const auto first = layout(source).edit.replacement;
        const auto optimized = recompute(source, 0, true);
        const QString output = apply(source, optimized.patches);
        PatternOptimizationParameters options;
        options.recognition = PatternRecognitionMode::Prioritized;
        const auto final = optimizeHandOrderPatterns(output, SimaiParser::validateSyntax(output), 0, output.size(), {}, options);
        const bool follows = (!layoutMustMatch || first == expected) && output == expected
            && apply(output, final.patches) == expected && optimized.confirmedConflictNotes == 0;
        if (!follows) QTextStream(stderr) << label << " conflicts=" << optimized.confirmedConflictNotes << "\nlayout: " << first
            << "\ncontext: " << output << "\npattern: " << apply(output, final.patches) << '\n';
        expect(follows, label);
    };
    fullDefaults(QStringLiteral("(222){4}5x~r/6x~l,3x~r/5x~l,5x~r/7x~l,2x~r/5x~l,\n{8}5~r/6~l,,1~r,,"),
        "relaxed moving Eachs reset a fixed-key role as the pair walks across the centre");
    fullDefaults(QStringLiteral("(222){4}5x-3[8:1]~[head=l;track=0:l],2x-6[8:1]~[head=r;track=0:r],"
        "7x-3[8:1]~[head=l;track=0:l],8b~r,"), "relaxed alternating star strikes retain their natural trace hand");
    fullDefaults(QStringLiteral("(222){4}2~r/1-5[8:1]~[head=l;track=0:l],4~r,4-8[8:1]~[head=r;track=0:r],7~l,"
        "\n{4}7-3[8:1]~[head=l;track=0:l],2~r,2-6[8:1]~[head=r;track=0:r],7~l,"
        "\n{4}7-2[8:1]~[head=l;track=0:l],3-6[8:1]~[head=r;track=0:r],8-5[8:1]~[head=l;track=0:l],4-1[8:1]~[head=r;track=0:r],"
        "\n{4}7-3[8:1]~[head=l;track=0:l],3V15[4:1]*V16[4:1]~[head=r;branch0=0:r;branch1=0:l],,,"),
        "alternating natural slides do not absorb the later two-hand fork", false);
    fullDefaults(QStringLiteral("(222){1}1xw5[2:1]~[head=r;track=split:0:r&0:l],\n{1}8w4[2:1]~[head=l;track=split:0:r&0:l],"
        "\n{1}1-5[2:1]~[head=l;track=0:l]/2-4[2:1]~[head=r;track=0:r],"
        "\n{1}7-5[2:1]~[head=l;track=0:l]/8-4[2:1]~[head=r;track=0:r],"
        "\n{1}2-7[2:1]~[head=r;track=0:r]/3-6[2:1]~[head=l;track=0:l],"
        "\n{1}6-3[2:1]~[head=r;track=0:r]/7-2[2:1]~[head=l;track=0:l],"),
        "ordinary Wifi keeps both hands for the trace and its natural head", false);
    fullDefaults(QStringLiteral("(222){2}2b>6[8:3]~[head=r;track=0:r],1~l,\n{2}7b<3[8:3]~[head=l;track=0:l],8~r,"
        "\n{2}2b>6[8:3]~[head=r;track=0:r],7b<3[8:3]~[head=l;track=0:l],"),
        "loose adjacent endpoint joins keep independent tracking hands", false);
    fullDefaults(QStringLiteral("(222){8}3x~r/7x~l,8~l,1~r,2x~r/6x~l,1~r,8~l,"
        "7x~l/1x-4[8:1]~[head=r;track=0:r],,\n{4}1-6[8:1]~[head=r;track=0:l],"
        "1-5[8:1]~[head=l;track=0:r],1~r,3~r/7~l,"),
        "unoccupied same-key launches share the strike and distribute successive traces", false);
    fullDefaults(QStringLiteral("(222){8}7~l/8~r,1x-3[8:1]~[head=r;track=0:r],6~l,"
        "1x-7[8:1]~[head=r;track=0:r],4~l,1x-3[8:1]~[head=r;track=0:r],5~l,1x-7[8:1]~[head=r;track=0:r],"),
        "same-key launches with the other hand striking keep one tracing hand", false);
    fullDefaults(QStringLiteral("(222){8}4~r/5-8[8:1]~[head=l;track=0:l],,1V37[4:1]~[head=r;track=0:r],,7~l,8~l,"
        "8v2[4:3]*v5[4:3]~[head=l;branch0=0:r;branch1=0:l],8~l,\n{1},"), "a waiting same-head fork leaves a tap free and splits by branch side");
    fullDefaults(QStringLiteral("(222){4}5~r/6~l,4~r/5~l,3~r/4~l,2~r/3~l,"
        "\n{16}1~l/2~r,,,,1~r/8~l,,,,7~l/8~r,,,,1~r,,1~r,8~l,"),
        "relaxed moving Each roles stop where preparation for the finer subdivision begins");
    fullDefaults(QStringLiteral("(222){8}2x~r/5-1[8:1]~[head=l;track=0:l],,3~r,4~r,5-1[8:1]~[head=r;track=0:r],"
        "8-6[8:1]~[head=l;track=0:l],5~r,8-4[8:1]~[head=l;track=0:l],"
        "\n{8},1>3[8:1]~[head=r;track=0:r]/8<6[8:1]~[head=l;track=0:l],,8~l/1-5[8:1]~[head=r;track=0:r],,1~r/5~l,6~l,7~l,"
        "\n{8}8-4[8:1]~[head=l;track=0:l],4~r,3~r/8~l,2-6[8:1]~[head=r;track=0:r],,2~r/1<7[8:1]~[head=l;track=0:l],,"
        "1-5[8:1]~[head=l;track=0:l]/2>4[8:1]~[head=r;track=0:r],"),
        "near-side entry and its returns leave the independent left-hand Slide line intact", false);
    fullDefaults(QStringLiteral("(222){8}3~r/5~l,6~l,4~r/7~l,3~r,2~r/6~l,7~l,1~r/8h[4:1]~l,,"
        "\n{16}3~r,7~l,3~r,7~l,2b~r,6~l,2~r,6~l,1~r,5~l,1b~r,5~l,8-4[8:1]~[head=r;track=0:r],4~l,8~r,4~l,"),
        "a compact two-hand reach keeps its motion through the Slide and return", false);
    fullDefaults(QStringLiteral("(210){8}2-5[8:1]~[head=r;track=0:r],6-1[8:1]~[head=l;track=0:l],2~r,6~l,"
        "2-5[8:1]~[head=r;track=0:r],6-1[8:1]~[head=l;track=0:l],2~r,6~l,"),
        "both occurrences of paired launch taps retain independent tracks across adjacent endpoints");
    fullDefaults(QStringLiteral("(150){8}7-4[8:1]~[head=l;track=0:l],3-8[8:1]~[head=r;track=0:r],7~l,3~r,"),
        "a relaxed mirrored launch pair is not a single stroke");
    fullDefaults(QStringLiteral("(210){4}3~r/4~l,4~r/5~l,5~r/6~l,4~r/5~l,"),
        "relaxed overlapping chords release the shared key instead of crossing hands");
    fullDefaults(QStringLiteral("(210){4}3~r/4>1[4:1]~[head=l;track=0:r],4~r/5h[4:1]~l,,"),
        "a launch beside a Hold can change the tracing hand independently of the star");
    fullDefaults(QStringLiteral("(210){4}8~l/1>8[2:3]~[head=r;track=0:r],C1f~l,,,"
        "{8}1h[4:1]~l,,,1h[4:1]~l,,,1~l,,"),
        "a long arc keeps the star hand while the other hand returns to the entry lane", false);
    const auto looseCandidates = scan(QStringLiteral("(222){2}2b>6[8:3],7b<3[8:3],"));
    {
        const auto notes = SimaiParser::validateSyntax("(150){16}1,4,1,4,{1},,,,{16}1,4,1,4,4~r,").noteMarkers;
        QVector<InteractionPhases> groups(2);
        for (int i = 0; i < 8; ++i) {
            groups[i / 4].steps.append({&notes.at(i), bool(i % 2)});
            groups[i / 4].preferred = HandOrderHand::Right;
        }
        const auto alone = reviewInteractionPhases({groups.first()}, notes, 4.0);
        const auto repeated = reviewInteractionPhases(groups, notes, 4.0);
        expect(alone.first() == HandOrderHand::Right && repeated.first() == HandOrderHand::Left
            && repeated.last() == HandOrderHand::Left,
            "a clear exit on the later repeat guides an ambiguous first interaction across a long gap");
        groups[0].allowLeft = false;
        expect(reviewInteractionPhases(groups, notes, 4.0).first() == HandOrderHand::Right,
            "reverse evidence cannot change an occupied or protected start hand");
    }
    expect(std::any_of(looseCandidates.patternSuggestions.cbegin(), looseCandidates.patternSuggestions.cend(), [](const auto& pattern) {
        return pattern.registryId == QStringLiteral("S07") && pattern.preferred >= 0
            && pattern.variants.at(pattern.preferred).choiceKey == QStringLiteral("natural_sides")
            && std::any_of(pattern.variants.cbegin(), pattern.variants.cend(), [](const auto& choice) {
                return choice.choiceKey == QStringLiteral("continuous_tracks");
            });
    }), "a feasible loose join still offers optional one-stroke tracking");
    const QString reverseTrack = "(178){8}5~l,,3~r/4~l,,5~r/6~l,,3~r,3<6[4:1]~[head=r;track=0:l],"
        "\n{8},6~r,,1~r,1~r,,4~r/5~l,,";
    const QString naturalTrack = "(178){8}5~l,,3~r/4~l,,5~r/6~l,,3~r,3<6[4:1]~[head=r;track=0:r],"
        "\n{8},6~l,,1~l,1~l,,4~r/5~l,,";
    const auto arcLayout = layout(stripAnnotations(reverseTrack));
    const auto arc = recompute(reverseTrack, 0, true);
    if (apply(reverseTrack, arc.patches) != naturalTrack) QTextStream(stderr) << apply(reverseTrack, arc.patches) << '\n';
    expect(arcLayout.edit.replacement == naturalTrack && !arcLayout.tapLaneReservedTracks.isEmpty()
        && apply(reverseTrack, arc.patches) == naturalTrack && arc.confirmedConflictNotes == 0,
        "a cross-side arc launches with the star hand while the opposite hand covers the landing key and rebound");
    const QString releasedHolds = "(288){4}2q5[4:3],8h[2:1],,,"
        "\n{12}7h[12:5],,,6,,6,,,4,5,,,"
        "\n{12}2h[12:5],,,1,,1,,,4,5,,,"
        "\n{4}5/6,1/7,3/4,1/8,";
    const QString naturalAfterHolds = "(288){4}2q5[4:3]~[head=r;track=0:r],8h[2:1]~l,,,"
        "\n{12}7h[12:5]~l,,,6~r,,6~r,,,4~r,5~l,,,"
        "\n{12}2h[12:5]~r,,,1~l,,1~l,,,4~r,5~l,,,"
        "\n{4}5~r/6~l,1~r/7~l,3~r/4~l,1~r/8~l,";
    const auto held = recompute(releasedHolds, 0, true);
    expect(layout(releasedHolds).edit.replacement == naturalAfterHolds
        && apply(releasedHolds, held.patches) == naturalAfterHolds && held.confirmedConflictNotes == 0,
        "both hands return to their own sides after Hold tails while occupied taps still use the free hand");
    const QString movingStair = "(288){4}4h[8:1]~r/6h[8:1]~l,3h[8:1]~r/5h[8:1]~l,4h[8:1]~r/6h[8:1]~l,3h[8:1]~r/5h[8:1]~l,"
        "\n{8}6~l,5~r,7~l,4~r,5~l,3~r,4~l,2~r,"
        "\n{4}8~l,2~r/7~l,3~r/6~l,4~r/5~l,";
    const auto stairs = recompute(movingStair, 0, true);
    const auto stairsParsed = SimaiParser::validateSyntax(movingStair);
    const auto steps = scan(movingStair);
    PatternOptimizationParameters priorities;
    priorities.recognition = PatternRecognitionMode::Prioritized;
    const auto finalSteps = optimizeHandOrderPatterns(movingStair, stairsParsed, 0, movingStair.size(), {}, priorities);
    const auto contextStairs = apply(movingStair, stairs.patches);
    if (contextStairs != movingStair) QTextStream(stderr) << contextStairs << '\n';
    expect(apply(movingStair, steps.patches) == movingStair
        && apply(movingStair, finalSteps.patches) == movingStair
        && contextStairs == movingStair && stairs.confirmedConflictNotes == 0,
        "the end of an alternating staircase does not become a one-hand sweep across a slower subdivision");
    const QString sharedKeys = "(150){8}1,1/5,5,1/5,1,1/5,";
    for (const QString assigned : {QString("(145){8}3~r,4~r,5~l,6~l,"),
                                   QString("(145){8}6~l,5~l,4~r,3~r,"),
                                   QString("(145){8}1>4[8:1]~[head=r;track=0:r],4~l,4~l,,8<5[8:1]~[head=l;track=0:l],5~r,5~r,,")}) {
        const auto source = stripAnnotations(assigned);
        const auto plan = recompute(source, 0, true);
        expect(apply(source, plan.patches) == assigned && plan.confirmedConflictNotes == 0,
            "relaxed cross-half stairs and mirrored landing-lane taps preserve the natural slide hand");
    }
    const auto fastStairs = prioritized("(140){16}3,4,5,6,");
    expect(!fastStairs.isEmpty() && fastStairs.first().registryId == "T05"
        && fastStairs.first().variants.at(fastStairs.first().preferred).choiceKey != "natural_sides",
        "fast cross-half stairs keep the alternating phase option as the default");
    for (const QString text : {QStringLiteral("(185){16}2h[8:3]/5,,,,4,5,6>3[8:3],,,,4,,4,,,,"),
                               QStringLiteral("(185){16}7h[8:3]/4,,,,5,4,3<6[8:3],,,,5,,5,,,,"),
                               QStringLiteral("(139){16}A3/E4/A4,,A3/E4/A4,,A3/E4/A4,,A3/E4/A4,,")}) {
        const auto result = recompute(text, 0, true);
        for (const auto& row : result.rows) if (!row.fullReplayVerified)
            QTextStream(stderr) << apply(text,result.patches) << " at " << row.start << " grade=" << row.judgementQuality << '\n';
        expect(!result.rows.isEmpty() && result.confirmedConflictNotes == 0 && !result.conflictReviewLimited
            && std::all_of(result.rows.cbegin(), result.rows.cend(), [](const auto& row) { return row.fullReplayVerified; }),
            "both mirrored held sweeps and repeated native Touch groups pass the full physical replay");
    }
    for (const QString launch : {QStringLiteral("(185){8}1>4[8:1],,1,1-5[8:1],,8,"),
                                 QStringLiteral("(185){8}8<5[8:1],,8,8-4[8:1],,1,")}) {
        const auto result = recompute(launch, 0, true);
        const auto annotated = SimaiParser::validateSyntax(apply(launch, result.patches));
        expect(annotated.ok && annotated.noteMarkers.size() == 4
            && !annotated.noteMarkers[0].handOrderTrackStops.isEmpty()
            && annotated.noteMarkers[0].handOrderTrackStops.first().hand == annotated.noteMarkers[1].handOrderHead
            && std::all_of(result.rows.cbegin(), result.rows.cend(), [](const auto& row) { return row.fullReplayVerified; }),
            "a mirrored launch shares the same-lane tap with the actual tracing hand");
    }
    const auto sharedPlan = recompute(sharedKeys, 0, true);
    expect(apply(sharedKeys, sharedPlan.patches) == "(150){8}1~r,1~r/5~l,5~l,1~r/5~l,1~r,1~r/5~l,"
        && std::all_of(sharedPlan.rows.cbegin(), sharedPlan.rows.cend(), [](const auto& row) { return row.fullReplayVerified; }),
        "combined search replays and writes the ordinary single/Each hand assignments");
    const QString sweep = "(180){32}1,2,3,4,,,,,,,,5,";
    const QString staleSweep = "(180){32}1~l,2~l,3~l,4~l,,,,,,,,5,";
    const auto fresh = recompute(sweep, 0, true);
    const auto recalculated = recompute(staleSweep, 0, true);
    const auto sweepSyntax = [](const BasicResult& result) {
        for (const auto& group : result.patternSuggestions)
            if (group.registryId == "T28" && group.preferred >= 0) return group.variants.at(group.preferred).syntax;
        return QString();
    };
    expect(sweepSyntax(fresh) == "1~r,2~r,3~r,4~r" && sweepSyntax(recalculated) == sweepSyntax(fresh)
        && apply(staleSweep, recalculated.patches) == apply(sweep, fresh.patches),
        "recomputing a crossed sweep uses the same structural default and final assignments as clean input");
    const auto protectedSweep = recompute(staleSweep, 0, false);
    expect(apply(staleSweep, protectedSweep.patches).contains("1~l,2~l,3~l,4~l"),
        "the protected mode retains manual sweep assignments");
    const QString locked = "(180){32}7h[1:1]~r,1~r,2~r,3~r,4~r,";
    const auto selection = recompute(locked, locked.indexOf("1~r"), true);
    // Physical review can withhold the sweep. Even a manual alternative must respect the Hold.
    expect(selection.patternSuggestions.size() == 1 && selection.patternSuggestions.first().registryId == "T28"
        && std::all_of(selection.patternSuggestions.first().variants.cbegin(), selection.patternSuggestions.first().variants.cend(),
            [](const auto& variant) { return variant.syntax == "1~l,2~l,3~l,4~l"; })
        && apply(locked, selection.patches).startsWith("(180){32}7h[1:1]~r,"),
        "recalculation keeps the Hold outside the selection as occupied context");
    for (int rotation = 0; rotation < 8; ++rotation) for (int mirror : {1, -1}) {
        QString text = "(150){16}";
        for (int n = 0; n < 9; ++n) text += QString::number((rotation + mirror * (QVector<int>{3,4,1}.at(n % 3) - 1) + 16) % 8 + 1) + ',';
        const auto r = scan(text);
        expect(r.patternSuggestions.size() == 1 && r.patternSuggestions.first().registryId == "T06"
            && r.patternSuggestions.first().definite, "triangle survives rotation and mirror");
        const auto parsed = SimaiParser::validateSyntax(apply(text, r.patches)); bool alternating = true;
        for (int i = 1; i < parsed.noteMarkers.size(); ++i) alternating &= parsed.noteMarkers[i].handOrderHead != parsed.noteMarkers[i-1].handOrderHead;
        expect(alternating && stripAnnotations(apply(text,r.patches)) == text, "triangle stays in one alternating phase without native edits");
    }
    for (const auto& ordinary : {QString("(150){8}1,1,4,4,6,3,5,"),
        QString("(120){4}2,2,2,"), QString("(150){16}1,4,6,"),
        QString("(150){16}1,3,6,2,7,4,")})
        expect(scan(ordinary).patternSuggestions.isEmpty(), "ordinary pairs, slow repeated notes and unrelated points are not named patterns");
    for (int bpm : {150, 185, 240}) for (int rotation = 0; rotation < 8; ++rotation)
        for (int mirror : {1, -1}) for (const QString& modifier : {QString(), QString("x"), QString("b")}) {
            QString text = QString("(%1){16}").arg(bpm);
            for (int lane : {2, 1, 3})
                text += QString::number((rotation + mirror * (lane - 1) + 16) % 8 + 1) + modifier + ',';
            const auto result = scan(text);
            bool folded = result.patternSuggestions.size() == 1
                && result.patternSuggestions.first().registryId == "T06";
            const auto assigned = SimaiParser::validateSyntax(apply(text, result.patches));
            const auto layout = miacode::chart_transform::basicHandOrderLayoutInSelection(text, 0, 0);
            const auto laidOut = SimaiParser::validateSyntax(layout.edit.replacement);
            for (int i = 1; folded && i < 3; ++i)
                folded &= assigned.noteMarkers[i].handOrderHead != assigned.noteMarkers[i-1].handOrderHead
                    && laidOut.noteMarkers[i].handOrderHead != laidOut.noteMarkers[i-1].handOrderHead;
            expect(folded && stripAnnotations(apply(text,result.patches)) == text
                && stripAnnotations(layout.edit.replacement) == text,
                "fast folded triples alternate in rules and basic layout across geometry and modifiers");
        }
    const QString folds = "(185){16}3/7,,2,1,3,,7,8,6,,";
    const auto foldLayout = miacode::chart_transform::basicHandOrderLayoutInSelection(folds, 0, 0);
    expect(foldLayout.edit.replacement == "(185){16}3~r/7~l,,2~r,1~l,3~r,,7~l,8~r,6~l,,",
        "two short folded triples continue their own alternating roles after an Each");
    expect(scan("(185){8}2,1,3,").patternSuggestions.isEmpty(),
        "a relaxed three-point turn does not force a fast triangle default");
    const QString staleFold = "(185){16}2~l,1~l,3~l,";
    expect(apply(staleFold,scan(staleFold).patches) == "(185){16}2~r,1~l,3~r,",
        "fold inference does not use old annotation hands as an answer prior");
    const QString mixedTrill = "(185){16}1~r,2-5[1##0.45]~[head=r;track=0:r|0.5:l],"
        "1$~l,2~l,1b~l,2~l,1~l,2~l,3~r,7~l,E";
    const auto trill = scan(mixedTrill);
    const QString trillResult = apply(mixedTrill, trill.patches);
    const auto mixedNotes = SimaiParser::validateSyntax(trillResult);
    bool followsPhase = mixedNotes.noteMarkers.size() == 10;
    for (int i = 1; followsPhase && i < 8; ++i)
        followsPhase &= mixedNotes.noteMarkers.at(i - 1).handOrderHead != mixedNotes.noteMarkers.at(i).handOrderHead;
    expect(trill.patternSuggestions.size() >= 1 && trill.patternSuggestions.first().registryId == "T01"
        && followsPhase && trillResult.contains("track=0:r|0.5:l") && stripAnnotations(trillResult) == stripAnnotations(mixedTrill),
        "a mixed Tap and star trill keeps one phase through its last strike and preserves the handoff");
    const QString eighthPair = "(240){8}5~l,5~r,E";
    expect(apply(eighthPair, scan(eighthPair).patches) == "(240){8}5~l,5~l,E",
        "a split same-key eighth-note pair is repaired by pattern optimization");
    const QString continuousMirror = "(150){12}7,5,8,2,4,1,7,3,5,4/6,";
    const auto mirroredRun = scan(continuousMirror);
    expect(mirroredRun.patternSuggestions.size() == 1 && mirroredRun.patternSuggestions.first().registryId == "T06"
        && apply(continuousMirror, mirroredRun.patches).contains("7~l,5~r,8~l,2~r,4~l,1~r,"),
        "adjacent reflected triples are identified inside a longer regular stream");
    const QString foldIntoHold = "(118){16}2h[16:7]~r,,,,E4~l,,,4,3,5,5h[8:3],,E5~r,";
    const auto joined = scan(foldIntoHold);
    expect(apply(foldIntoHold, joined.patches) == "(118){16}2h[16:7]~r,,,,E4~l,,,4~l,3~r,5~l,5h[8:3]~l,,E5~r,",
        "triangle phase uses the entering Hold and retains its final hand on the following same-key Hold");
    const QString activeHold = "(150){16}3h[4:1]~r,4,3,5,";
    const auto lockedTriangle = scan(activeHold);
    expect(apply(activeHold, lockedTriangle.patches) == "(150){16}3h[4:1]~r,4~l,3~r,5~l,"
        && lockedTriangle.patternSuggestions.size() == 1
        && lockedTriangle.patternSuggestions.first().variants.at(lockedTriangle.patternSuggestions.first().preferred).choiceKey == "mirror",
        "one occupied head flips the entire triangle instead of changing one label");
    const QString noCoherentPhase = "(150){16}1h[2:1]~r,4,3,5,";
    const auto blockedTriangle = scan(noCoherentPhase);
    expect(blockedTriangle.patternSuggestions.size() == 1 && blockedTriangle.patternSuggestions.first().preferred < 0
        && blockedTriangle.patches.isEmpty(), "a sustained conflict on both phases leaves the triangle for explicit review");
    const QString moving = "(130){16}2h[8:1]~r/5~l,,,,1,3,8,4,7,5,6,,2~r/4~l,2~r,8~l,";
    const auto movingPlan = scan(moving);
    expect(apply(moving, movingPlan.patches).contains("1~l,3~r,8~l,4~r,7~l,5~r,6~l,,2~r/4~l,2~r,8~l"),
        "moving interaction uses both the entering Hold and the following configuration");
    const QString paginated = "(130){16}4~r,5~l,6~l,";
    const auto pagination = scan(paginated);
    expect(pagination.patternSuggestions.size() == 1 && pagination.patternSuggestions.first().registryId == "T28"
        && pagination.patternSuggestions.first().preferred < 0 && pagination.patches.isEmpty(),
        "the final review retains a coherent two-hand split of a short moderate sweep");
    const QString umi = "(150){8}1-5[4:1],3,1/5-1[4:1],7,5/1-5[4:1],3,1,,,,";
    const auto u = scan(umi);
    expect(u.patternSuggestions.size() == 1 && u.patternSuggestions.first().registryId == "N01", "head/off-lane/launch triplets identify Umiyuri");
    if (!u.patternSuggestions.isEmpty()) {
        const auto& variants = u.patternSuggestions.first().variants;
        expect(variants.size() == 2, "Umiyuri retains its start-hand mirror");
        const auto parsed = SimaiParser::validateSyntax(apply(umi, variants.first().patches));
        bool same = true; QVector<HandOrderHand> stars;
        for (const auto& m : parsed.noteMarkers) if (m.type == "slide") {
            stars.append(m.handOrderHead); same &= m.handOrderHead == m.handOrderTrackStops.first().hand;
            for (const auto& tap : parsed.noteMarkers) if (tap.type == "tap"
                && tap.second > m.second && tap.second <= m.slideTraceSecond + 1e-7
                && (tap.lane == m.lane || std::abs(tap.second - (m.second + m.slideTraceSecond)/2) < 1e-7))
                same &= tap.handOrderHead == m.handOrderHead;
        }
        expect(same && stars.size() == 3 && stars[0] != stars[1] && stars[0] == stars[2], "each Umiyuri hand strikes all three heads and follows its own slide; groups alternate");
    }
    for (const QString& stars : {QString("(150){4}1-5[4:1]/1-3[4:1],"), QString("(150){4}1-3[4:1]*-5[4:1],")}) {
        const auto s = scan(stars); const auto parsed = SimaiParser::validateSyntax(apply(stars,s.patches));
        bool correct = parsed.noteMarkers.size() == 2;
        for (const auto& m : parsed.noteMarkers) correct &= !m.handOrderTrackStops.isEmpty()
            && m.handOrderTrackStops.first().hand == (m.endLane == 5 ? HandOrderHand::Left : HandOrderHand::Right);
        expect(s.patternSuggestions.size() == 1 && correct, "forked stars assign 1-5 left and 1-3 right independently of branch spelling/order");
    }
    const QString simple = "(150){8}4,4,5,5,6,3,5,";
    for (const QString& sweeping : {QString("(150){16}1,2,3,"), QString("(150){16}1,2,3,1,2,3,"),
            QString("(150){16}1,3,5,"), QString("(150){16}1,3,5,1,3,5,"),
            QString("(150){16}1,2,3,4,1,2,3,4,"), QString("(150){16}1,2,3,4,5,6,7,8,1,2,3,4,5,6,7,8,"),
            QString("(150){16}1b,,,2x,,,3x,,,4x,,,5x,,,6x,,,7x,,,8x,,,1x,,,2x,,,3x,,,4x,,,5x,,,6x,,,7x,,,8x,,,")}) {
        const auto sweep = scan(sweeping);
        bool sweepChoices = sweep.patternSuggestions.size() == 1;
        if (sweepChoices) {
            const auto& group = sweep.patternSuggestions.first();
            sweepChoices &= group.preferred == 0 && group.variants.size() == 2
                && group.variants.first().strategy == "same_hand" && group.variants.last().strategy == "paginate";
            const auto defaults = group.variants.first().markers;
            for (const auto& marker : defaults) sweepChoices &= marker.handOrderHead == defaults.first().handOrderHead;
            const auto pages = group.variants.last().markers; int switches = 0;
            for (int n = 1; n < pages.size(); ++n) switches += pages[n].handOrderHead != pages[n-1].handOrderHead;
            sweepChoices &= switches > 0 && switches < pages.size() - 1;
        }
        expect(sweepChoices, "sweeps default to a whole-hand gesture and offer contiguous pagination without per-note alternation");
    }
    const QString anchored = "(150){8}2h[2:1]~r,,1,8,1,8,";
    const QString slideJacks = "(150){8}1-5[2:1]~r,,1~r,1~l,1~l,,,,";
    const auto slideChoices = scan(slideJacks);
    expect(slideChoices.patches.isEmpty() && !slideChoices.patternSuggestions.isEmpty()
        && slideChoices.patternSuggestions.first().preferred == -1,
        "a short repeated-key group with existing mixed roles under a Slide remains an explicit choice");
    const auto anchoredPlan = scan(anchored); bool holdSafe = !anchoredPlan.patternSuggestions.isEmpty();
    const auto anchorParsed = SimaiParser::validateSyntax(anchored);
    for (const auto& group : anchoredPlan.patternSuggestions) for (const auto& choice : group.variants)
        holdSafe &= respectsHoldLocks(anchorParsed.noteMarkers, choice.markers)
            && SimaiParser::validateSyntax(apply(anchored,choice.patches)).annotationErrors.isEmpty();
    expect(holdSafe, "every offered pattern choice honors an external Hold through its native tail");
    BasicParameters p; p.overwriteExisting = true; p.counterfactualBudget = 0;
    const auto inferred = inferBasicHandOrder(simple, SimaiParser::validateSyntax(simple), 0, simple.size(), p);
    const auto parsed = SimaiParser::validateSyntax(apply(simple,inferred.patches));
    const QVector<HandOrderHand> expected{HandOrderHand::Right,HandOrderHand::Right,HandOrderHand::Left,HandOrderHand::Left,HandOrderHand::Left,HandOrderHand::Right,HandOrderHand::Left};
    bool correct = parsed.noteMarkers.size() == expected.size();
    for (int i = 0; correct && i < expected.size(); ++i) correct &= parsed.noteMarkers[i].handOrderHead == expected[i];
    if (!correct) QTextStream(stderr) << apply(simple, inferred.patches) << '\n';
    expect(correct, "relaxed repeated pairs remain rrll rather than unnecessary alternation");
    const QString partial = "(150){16}3~l,4~l,1~l,3~l,4~l,1~l,";
    const auto selected = optimizeHandOrderPatterns(partial, SimaiParser::validateSyntax(partial), partial.indexOf("4~l") + 1, partial.size() - 2);
    expect(std::all_of(selected.patches.cbegin(), selected.patches.cend(), [&](const auto& patch) {
        return patch.start >= partial.indexOf("4~l") + 1 && patch.end <= partial.size() - 2;
    }), "a triangle default never changes a partially selected token");
    BasicParameters tiny; tiny.maxWorkUnits = 1000;
    const auto fast = optimizeHandOrderPatterns(umi, SimaiParser::validateSyntax(umi), 0, umi.size(), tiny);
    expect(fast.patternOutcome == "recognized" && fast.workUsed == 0 && !fast.workLimited, "structural defaults are independent of the solver work budget");
    return ok ? 0 : 1;
}
