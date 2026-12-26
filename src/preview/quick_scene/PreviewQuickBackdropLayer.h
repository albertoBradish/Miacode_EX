#pragma once

#include "core/scene/PreviewFrameState.h"

#include <QQuickItem>

class QQuickWindow;
class QSGNode;
class PreviewTextureRepository;

class PreviewQuickBackdropLayer
{
public:
    QSGNode* updateDropNode(
        QSGNode* oldNode,
        const miacode::preview::scene::PreviewFrameState& state,
        const QSize& renderSize,
        qreal leftExtension = 0.0
    ) const;

    QSGNode* updateBeatNode(
        QSGNode* oldNode,
        const miacode::preview::scene::PreviewFrameState& state,
        const QSize& renderSize
    ) const;

    QSGNode* updateNode(
        QSGNode* oldNode,
        const miacode::preview::scene::PreviewFrameState& state,
        const QSize& renderSize,
        QQuickWindow* window,
        PreviewTextureRepository* textures
    ) const;
};

// The PV-only intro hides the chart root. Keep this small layer below its banner and wipe.
class PreviewIntroDropItem final : public QQuickItem
{
public:
    static PreviewIntroDropItem* attach(QObject* overlay);
    void sync(const miacode::preview::scene::PreviewFrameState& frame);

private:
    explicit PreviewIntroDropItem(QQuickItem* slot);
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) override;
    miacode::preview::scene::PreviewFrameState state_;
};
