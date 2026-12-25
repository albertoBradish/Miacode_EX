#pragma once

#include "core/chart/model/TimelineData.h"
#include <QVector>

namespace miacode::hand_order { struct ChartDifficulty; }

namespace miacode::hand_order::phrases {

inline constexpr double timingTolerance = 1e-6;

struct Link {
    int previous;
    bool alternate;
    double weight;
};

// One decision at the moment of contact. A star and the stroke that starts a
// beat later are distinct decisions, even when they share a source token.
struct Stroke {
    const TimelineNoteMarker* note = nullptr;
    double start = 0.0, end = 0.0;
    QPointF entry, exit;
    bool trace = false, touch = false, hold = false, earlyLanding = false;
    bool sweep = false, chord = false, editable = false, rail = false;
    bool freeTap = false, followsSweepEntry = false;
    int sector = -1;
    int fixed = -1, preferred = -1, pinned = -1;
    int forbidden = 0, sharedForbidden = 0;
    bool allowSharing = false;
    double preference = 0.0;
    QVector<double> exchanges;
    bool relayCandidate = false;
    bool crosses() const { return !relayCandidate && !exchanges.isEmpty(); }
    QVector<Link> links;
};

bool planRelays(QVector<Stroke>& strokes, QVector<int>& hands);
void planPairedSlides(Stroke& a, Stroke& b);
void connectPlayerPhrases(QVector<Stroke>& strokes, const QVector<int>& heads, int sweepThreshold,
    const ChartDifficulty& difficulty);

} // namespace miacode::hand_order::phrases
