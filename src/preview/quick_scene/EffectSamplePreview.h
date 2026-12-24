#pragma once

#include "preview/quick_scene/PreviewQuickSceneRoot.h"
#include "core/scene/PreviewFrameState.h"
#include <QVariantMap>

// A silent, independent scene for a single sample in the effects gallery.
class EffectSamplePreview : public PreviewQuickSceneRoot {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject* sourceRuntime READ sourceRuntime WRITE setSourceRuntime NOTIFY sourceRuntimeChanged)
    Q_PROPERTY(QVariantMap sample READ sample WRITE setSample NOTIFY sampleChanged)
    Q_PROPERTY(double phase READ phase WRITE setPhase NOTIFY phaseChanged)
public:
    explicit EffectSamplePreview(QQuickItem* parent = nullptr);
    QObject* sourceRuntime() const;
    void setSourceRuntime(QObject* value);
    QVariantMap sample() const { return sample_; }
    void setSample(const QVariantMap& value);
    double phase() const { return phase_; }
    void setPhase(double value);

signals:
    void sourceRuntimeChanged();
    void sampleChanged();
    void phaseChanged();

private:
    void refreshAssets();
    void updateTime();
    QPointer<PreviewRuntime> source_;
    QMetaObject::Connection assetConnection_;
    miacode::preview::scene::PreviewFrameState state_;
    QVariantMap sample_;
    double phase_ = -1.0;
};
