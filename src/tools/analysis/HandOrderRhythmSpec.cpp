#include "core/analysis/hand_order/CombinedHandOrder.h"
#include "core/chart/document/SimaiDocument.h"
#include "core/chart/parser/HandOrderAnnotationSyntax.h"

#include <QCoreApplication>
#include <QTextStream>
#include <utility>

using namespace miacode::hand_order;

namespace {
int failures = 0;

void expect(bool ok, const QString& message)
{
    if (ok) return;
    ++failures;
    QTextStream(stderr) << "FAIL " << message << Qt::endl;
}

ChartDifficulty level(int slot, const QString& text, const QString& constant = {})
{
    const auto document = SimaiDocument::fromText(
        QStringLiteral("&lv_%1=%2\n&level_constant_%1=%3\n&inote_%1=(120){4}1,2,E\n")
            .arg(slot).arg(text, constant));
    return chartDifficulty(document, slot);
}

QString solve(const QString& text, ChartDifficulty difficulty = {}, int begin = 0, int end = 0)
{
    BasicParameters params;
    params.difficulty = difficulty;
    const auto parsed = SimaiParser::validateSyntax(text);
    const auto result = optimizeHandOrder(text, parsed, begin, end, params, {});
    QString output = text;
    for (auto it = result.patches.crbegin(); it != result.patches.crend(); ++it)
        output.replace(it->start, it->end - it->start, it->text);
    const auto verified = SimaiParser::validateSyntax(output);
    expect(result.error.isEmpty() && !result.truncated && !result.conflictReviewLimited
        && verified.ok && verified.annotationErrors.isEmpty() && !result.confirmedConflictNotes
        && stripAnnotations(output) == stripAnnotations(text), "invalid or degraded edit " + output);
    if (begin == end) {
        const auto again = optimizeHandOrder(output, verified, 0, 0, params, {});
        expect(again.error.isEmpty() && again.patches.isEmpty(), "unstable repeat " + output);
    }
    return output;
}

QString heads(const QString& text, ChartDifficulty difficulty = {})
{
    const auto notes = SimaiParser::validateSyntax(solve(text, difficulty)).noteMarkers;
    QString hands(notes.size(), '_');
    for (const auto& note : notes) {
        if (note.handOrderHead == HandOrderHand::Left) hands[note.parseOrder] = 'L';
        if (note.handOrderHead == HandOrderHand::Right) hands[note.parseOrder] = 'R';
    }
    return hands;
}
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const QString roll = "{16}2,2,2,2,2,2,2,2,";
    const auto master = level(5, "14");
    const auto expert = level(4, "11+");
    expect(master.slot == 5 && master.level == 14 && !master.plus, "explicit Master 14");
    expect(expert.slot == 4 && expert.level == 11 && expert.plus, "Expert plus");
    expect(!level(5, "14.5").plus && level(5, "14.6").plus && level(5, "14+").plus,
        "display-level boundary");
    expect(level(5, "", "13.7").level == 13 && level(5, "", "13.7").plus
        && !level(5, "14", "14.8").plus, "the explicit level takes priority over a separate constant");
    for (const auto& unknown : {"", "?", "99", "-1", "unknown"})
        expect(level(5, unknown).level == 14 && !level(5, unknown).plus, "unknown levels fall back to 14");
    expect(heads("(100)" + roll, master) == "RLRLRLRL" && heads("(100)" + roll, expert) == "RRRRRRRR",
        "the same medium-speed roll can be rebounded or alternated");
    expect(heads("(96)" + roll, level(5, "14+")) == heads("(96)" + roll, level(5, "14.8"))
        && heads("(96)" + roll, level(6, "14")) != heads("(96)" + roll, master),
        "equivalent plus labels agree and a borderline roll uses the difficulty slot");
    for (const auto& profile : {master, expert, level(6, "14.8")}) {
        expect(heads("(170)" + roll, profile) == "RLRLRLRL"
            && heads("(175){8}3,3,3,3,", profile) == "RRRR", "clear timing outweighs difficulty");
        expect(heads("(260){16}3,2,3,4,3,", profile) == "RLRLR"
            && heads("(260){16}6,7,6,5,6,", profile) == "LRLRL", "a fast pivot outranks a partial sweep");
        expect(heads("(190){16}1,2,2,3,2,2,1,2,", profile)
            == heads("(190){32}1,,2,,2,,3,,2,,2,,1,,2,,", profile), "empty subdivisions preserve the pulse");
    }
    expect(heads("(150){16}3,2,3,(180)4,3,2,3,,,,,,,,,,(179){16}6,7,6,5,6,7,6,")
        == "RLRLRLRLRLRLRL", "a tempo change keeps a pivot, a later mirror reflects it");
    const QString marked = "(180){16}1~l,8,1,8,1,8,1,{1},,";
    const QString repeated = "(180){32}1,,8,,1,,8,,1,,8,,1,{1},,";
    const QString reflected = "(184){16}8,1,8,1,8,1,8,{1},,";
    expect(heads(marked + repeated + reflected) == "LRLRLRLLRLRLRLRLRLRLR"
        && heads(repeated + reflected + marked) == "LRLRLRLRLRLRLRLRLRLRL",
        "a marked rested run also guides a repeated grid and a slightly faster reflection");
    const QString contrary = "(180){16}1~r,8,1,8,1,8,1,{1},,";
    expect(heads(marked + contrary + repeated) == "LRLRLRLRLRLRLRRLRLRLR",
        "conflicting examples preserve their own entries and leave the unmarked run independent");
    expect(heads("(180){16}2~l,2,2,2,2,2,{1},,(180){16}2,2,2,2,2,2,{1},,(90){16}2,2,2,2,2,2,{1},,")
        == "LRLRLRLRLRLRRRRRRR", "a long rest cannot transfer a jack across the interaction limit");
    expect(heads(marked + "(180){16}6h[2:1]~l,1,8,1,8,1,8,1,{1},,") == "LRLRLRLLRRRRRRR",
        "a repeated fragment with an occupied hand still follows the real Hold");
    const QString fixedRun = "(180){16}1~l,8~r,1~l,8~r,1~l,8~r,1~l,{1},,";
    const auto selectedRun = solve(fixedRun + repeated + reflected, master, fixedRun.size(),
        fixedRun.size() + repeated.size());
    expect(selectedRun.startsWith(fixedRun) && selectedRun.endsWith(reflected)
        && selectedRun.contains("1~l,,8~r,,1~l"), "only a complete selected repetition may be updated");
    expect(heads("(175){8}8/1,8/1,7/8,7/8,6/7,5/6,4/5,3/4,") == "LRLRLRLRRLRLRLRL"
        && heads("(175){8}1/8,1/8,2/1,2/1,3/2,4/3,5/4,6/5,") == "RLRLRLRLLRLRLRLR",
        "moderate walking chords release and re-grip in spatial order");
    expect(heads("(176){16}1/5,2/6,3/7,4/8,5/1,") == "RLRLRLRLRL", "fast paired sweeps keep both rails");
    for (int start = 1; start <= 8; ++start) {
        for (int direction : {-1, 1}) {
            QString turn;
            for (int n = 0; n <= 8; ++n)
                turn += QString::number((start - 1 + direction * n + 8) % 8 + 1) + ',';
            const QString expected(9, start <= 4 ? 'R' : 'L');
            for (const auto& prefix : {"(150){16}", "(75){32}", "(300){8}"}) {
                const auto source = prefix + turn + "{1},,,,";
                expect(heads(source) == expected, "the return key must close the turn " + source);
            }
        }
    }
    expect(heads("(200){16}4,5,3/6,") == "RLRL" && heads("(200){16}5,4,6/3,") == "LRLR",
        "two seam taps open into a chord without a spurious sweep");
    expect(heads("(180){32}3,4,7,6,3,4,7,6,") == "RRLLRRLL"
        && heads("(180){32}6,5,2,3,6,5,2,3,") == "LLRRLLRR", "alternating pairs avoid airborne diameter jumps");
    expect(heads("(180){16}4,2,8,6,4,2,8,6,4,2,8,6,") == "RLRLRLRLRLRL"
        && heads("(180){16}5,7,1,3,5,7,1,3,5,7,1,3,") == "LRLRLRLRLRLR",
        "a balanced four-lane rotation has a mirrored entry");
    const auto ordered = heads("(200){8}2/5,3,2,4/5,5,7,");
    auto shuffled = heads("(200){8}5/2,3,2,5/4,5,7,");
    if (shuffled.size() == 8) {
        std::swap(shuffled[0], shuffled[1]);
        std::swap(shuffled[4], shuffled[5]);
    }
    expect(ordered.size() == 8 && ordered == shuffled, "swapping Each members preserves the surrounding singles");
    expect(heads("(125){16}5/2,1,4,6/7,6,3,7/6,8,6,5/2,")
        == heads("(125){32}5/2,,1,,4,,6/7,,6,,3,,7/6,,8,,6,,5/2,,"),
        "mixed chords are stable on both sides of floating point rounding");
    expect(heads("(180){16}7,A2,7,A3,7,A4,7,A5,7,A6,7,A7,") == "LRLRLRLRLRLR"
        && heads("(180){16}2,A7,2,A6,2,A5,2,A4,2,A3,2,A2,") == "RLRLRLRLRLRL",
        "a Touch stream leaves the repeated outer key to one hand");
    expect(heads("(168){8}3/B2,3/B1,3/B8,") == "RLRLRL"
        && heads("(168){8}B2/3,B1/3,B8/3,") == "LRLRLR"
        && heads("(168){8}B2/3~l,B1/3,B8/3,") == "RLRLRL",
        "a repeated key and moving sensor are separate hands in either spelling");
    expect(heads("(180){8}6/E8,6/E1,6~r/E2,6/E3,6/E4,") == "RLRLRLRLRL"
        && heads("(180){8}3/B6,3/B5,3/B4,6h[2:1]~l,B2,B1,") == "RLRLRLLRR",
        "a marked middle beat anchors the pair, a new Hold stops it");
    expect(heads("(180){80}A1/A8,D2/D8,A2/A7,D3/D7,A3/A6,D4/D6,A4/A5,") == "RLRLRLRLRLRLRL"
        && heads("(180){80}A8/A1,D8/D2,A7/A2,D7/D3,A6/A3,D6/D4,A5/A4,") == "LRLRLRLRLRLRLR"
        && heads("(180){80}A1/A8,A2/A7,A3/A6,A4/A5,") == "RLRLRLRL",
        "two palms can pass through consecutive sensors within a button contact");
    expect(heads("(168){4}B1/B8/B2,B5/B4/B6,") == "RRRLLL"
        && heads("(168){4}B8/B1/B7,B4/B5/B3,") == "LLLRRR"
        && heads("(168){4}B3/B2/B4,B7/B6/B8,") == heads("(168){4}B4/B2/B3,B8/B6/B7,"),
        "compact clusters preserve their palm across a seam and a permutation");
    expect(heads("(168){8}3h[4:1]/2h[4:1],,,7/6,7/6,") == "LRLRLR"
        && heads("(168){8}2h[4:1]/3h[4:1],,,6/7,6/7,") == "RLRLRL",
        "vertically aligned Holds use height when both keys have the same horizontal position");
    expect(heads("(168){4}3-7[8:1],3/2,7/2,") == "LLRLR"
        && heads("(168){4}6-2[8:1],6/7,2/7,") == "RRLRL"
        && heads("(168){4}3-7[8:1],2/3,2/7,") == "LRLRL",
        "a launch accompanied by a key in the same column reflects and survives a slash swap");
    expect(heads("(170){8}2-6[8:1],,6,5-2[8:1],,5/4-1[8:1],,,") == "RLLLR"
        && heads("(170){8}2-6[8:1],,6,5-2[8:1],,4-1[8:1]/5,,,") == "RLLRL"
        && heads("(170){8}7-3[8:1],,3,4-7[8:1],,4/5-8[8:1],,,") == "LRRRL",
        "a paired star interrupts a relaxed sweep and the other hand finishes its previous trace");
    for (const auto* tempo : {"(90)", "(150)", "(210)"}) {
        const auto forward = heads(QString(tempo) + "{4}1-5[4:1],2-6[4:1],3-7[4:1],4-8[4:1],5-1[4:1],,,");
        const auto reverse = heads(QString(tempo) + "{4}8-4[4:1],7-3[4:1],6-2[4:1],5-1[4:1],4-8[4:1],,,");
        expect((forward == "LRLRL" && reverse == "RLRLR") || (forward == "RLRLR" && reverse == "LRLRL"),
            "a new launch at the previous tail keeps both hands available in turn");
    }
    expect(heads("(160){16}D1,D8,D7,D6,D5,D4,D3,D2,D1,") == "LLLLLLLLL"
        && heads("(160){16}D1,D2,D3,D4,D5,D6,D7,D8,D1,") == "RRRRRRRRR",
        "a central sensor follows the direction of the sweep");
    expect(heads("(160){4}3h[4:1]~r,{24}E1,E2,E3,E4,E5,E6,E7,E8,E1,") == "RLLLLLLLLL"
        && heads("(160){4}6h[4:1]~l,{24}E1,E8,E7,E6,E5,E4,E3,E2,E1,") == "LRRRRRRRRR",
        "a sweep follows its available wrist even when the other hand becomes free");
    expect(heads("(200){16}B2~l,B3,B4,B5,B6,B7,B8,B1,") == "LLLLLLLL"
        && heads("(200){16}1~l,2,3,4,5,6,7,8,1,") == "LLLLLLLLL",
        "the actual starting hand carries the inner and outer gestures");
    expect(heads("(160){16}E2~l,E3,E4,6h[2:1]~l,E5,E6,E7,E8,") == "LLLLRRRR",
        "a new Hold interrupts an earlier Touch gesture");
    const auto splitGesture = heads("(200){16}D8~r,D7,D6,D5,D4~l,D3,D2,D1,");
    expect(splitGesture.size() == 8 && splitGesture.at(0) == 'R' && splitGesture.at(4) == 'L',
        "two contradictory manual anchors stay byte-stable");
    expect(solve("(167){4}2/1-6[8:1],4-8[8:1],7,").startsWith(
        "(167){4}2~r/1-6[8:1]~[head=l;track=0:l],4-8[8:1]~[head=r;"), "a paired star prepares its next launch");
    expect(heads("(140){8}3-7[8:1],7,8,4-1[8:1],4,1,6-4[8:1],2,2,") == "RLLLRLLRR"
        && heads("(140){8}6-2[8:1],2,1,5-8[8:1],5,8,3-5[8:1],7,7,") == "LRRRLRRLL",
        "two off-side taps let a resting hand start its own slide");
    expect(solve("(250){8}7-1[8:1],,3,2-5[8:1],,8,8,").contains("3~r,2-5[8:1]~[head=r;"),
        "a tap and the next star can stay on the free hand during a slide");
    expect(heads("(200){16}7h[4:2]~l/2,2,2,2,2,2,2,2,") == "LRRRRRRRR",
        "manual Hold overrides the alternating roll");
    const QString partial = "(180){16}1~l,5,1,5,1,5,1~l,";
    const auto selected = solve(partial, master, partial.indexOf("5,"), partial.lastIndexOf("1~l") + 1);
    expect(selected.startsWith("(180){16}1~l,5~r,") && selected.endsWith(",1~l,")
        && selected.count('~') == 7, "a partial end token and adjacent locked phase are preserved");
    expect(heads("(176){4}E2h[1:1],,E6h[2:1],,B2/B3/B4/E4/B5,,") == "RLRRLLL"
        && heads("(176){4}E8h[1:1],,E4h[2:1],,B7/B6/B5/E6/B4,,") == "LRLLRRR",
        "each release fan needs a verified contact from both palms");
    expect(heads("(180){4}1h[4:2]~r/6h[4:2]~l,3,,,,E2h[1:1],,E6h[2:1],,B2/B3/B4/E4/B5,,")
        == "RL_RLRRLLL", "an impossible locked third contact cannot suppress a later recovery");
    expect(heads("(134){4}B2/B3/E5h[1:2],1h[4:1],B5,8h[4:1],B4,1h[4:1],B5,8h[4:1],B4,,,")
        == "RRLRLRLRLRL", "restore an entire Touch Hold before allocating its alternating neighbours");
    return failures ? 1 : 0;
}
