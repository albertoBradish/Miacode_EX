import QtQuick
import QtQuick.Effects

// Both wipes use a 60 fps authoring clock. Keep the outgoing card and its
// backdrop live during the closing sweep; exchange scenes only at full cover.
Item {
    id: root

    property int frame: 0
    property real fps: 60
    // Live preview enables asynchronous image loading; headless export keeps it synchronous.
    property bool asynchronousMedia: false

    // The chart 曲绘 (background image). Empty -> miacode logo fallback.
    property url backgroundImage: ""
    property url logoImage: "qrc:/icons/app-original.png"

    // ---- "片头" tab styling (IntroBannerSpec extras, set via setProperty) ----
    // Custom BACKDROP image: replaces the blurred 曲绘 backdrop only — the
    // card's jacket slot still shows the 曲绘. Empty -> 曲绘 backdrop.
    property url backdropImage: ""
    // false -> the backdrop image renders crisp (no MultiEffect blur pass).
    property bool backdropBlurEnabled: true
    // Soft drop shadow behind the whole card (the transparent-mode card can't
    // draw its own — MaimaiBannerCard.cardShadowEnabled is a no-op there).
    property bool cardShadowEnabled: true

    // ---- PV-preview style (IntroBannerSpec.pvPreview) ----
    property size dropViewport: Qt.size(width, height)
    property bool pvPreviewMode: false
    property bool chartPreviewMode: false
    property bool backgroundSuppressed: false
    readonly property bool stagePreviewHold: pvPreviewMode && frame < mergeFrame
    // Card + PV window [0, hold); also the cycle-2 start frame.
    property int pvPreviewHoldFrames: 510
    // true -> the caller composites the PV segment under this overlay, so the
    // hold leaves the frame transparent around the card.
    property bool pvPreviewVideoUnderlay: false
    property real pvPreviewBrightness: 0.8
    readonly property int pvFadeInFrames: 24
    // Preview only: the export page fades the card while its PV segment window
    // is dragged, so the PV under the card stays readable.
    property bool cardDimmed: false
    // Preview only: a paused PV-preview frame is a still of the segment — no
    // black fade-in cover and the card fully formed — so the picked moment
    // stays visible; the fade-in and card pop play during playback.
    property bool stillFrame: false
    // The card pops in (staggered build + scale bump, as in the classic intro)
    // over the PV while the PV is still fading up from black.
    readonly property int pvCardRevealStart: 12
    // Banner payload pulled from the chart (title/artist/designer/level/
    // difficulty/bpm/mode), forwarded to the embedded MaimaiBannerCard.
    property var bannerTrack: ({})
    property var bannerTemplateData: null

    // Dim tint over the blurred backdrop so the crisp card reads.
    property color backdropColor: "#000000"

    // Colour sampled from the transition plate.
    property color transitionBaseColor: "#CEA5FC"

    // Animated micro-motion texture on the blurred backdrop (backdrop layer ONLY,
    // below the card). 0 = grain, 1 = warp, 2 = caustic. bgTexAmp scales strength.
    property int  bgTexMode: 2
    property real bgTexAmp:  1.5

    implicitWidth: 1920
    implicitHeight: 1080
    width: implicitWidth
    height: implicitHeight

    readonly property url effectiveJacket:
        (backgroundImage.toString().length > 0) ? backgroundImage
                                                 : (logoImage.toString().length > 0 ? logoImage : "")
    // Backdrop source: the custom image when set, else the resolved 曲绘/logo.
    readonly property url effectiveBackdrop:
        (backdropImage.toString().length > 0) ? backdropImage : effectiveJacket

    // ---------- Cycle layout ----------
    // The wipe authors its inner animation across `cycleDuration` (123) frames;
    // each cycle is time-scaled to occupy `cycleNSpanFrames` REAL frames via
    // MaimaiTransition.cycleSpanFrames (so cycle 2 can match the 2.567s 转场.mp4).
    readonly property int cycleDuration: 123
    // Frames of the enter sweep skipped so cycle 1 opens at the full-cover hold.
    readonly property int cycle1EnterTrim: 58

    readonly property int cycle1Start:      0
    readonly property int cycle1SpanFrames: 68                     // full-cycle real span; trimmed part plays ~0.6s
    // The PV preview has no cycle 1 (cycle1End 0) and starts cycle 2 at its hold end.
    readonly property int cycle1End:        pvPreviewMode ? 0 : 36 // retract done (~0.6s)
    readonly property int cycle2Start:      pvPreviewMode ? pvPreviewHoldFrames : 195 // 3.25s
    readonly property int cycle2SpanFrames: 154                    // 2.567s == given 转场.mp4
    readonly property int cycle2End:        cycle2Start + cycle2SpanFrames // 349, wipe fully retracted (5.817s)

    // ---------- Reveal timing ----------
    // cardStartAbs / cardRevealFrames drive the blurred 曲绘 BACKDROP + dim only
    // (they ease in under the wipe and are revealed as it retracts).
    readonly property int cardStartAbs:     15  // backdrop ease-in begins (0.25s)
    readonly property int cardRevealFrames: 12  // backdrop ease-in dur
    // The CARD itself builds via a STAGGERED per-part fade-in (frame -> jacket ->
    // level -> text, see MaimaiBannerCard.partOpacity). It begins AFTER the cycle-1
    // wipe has nearly retracted so the assembly happens in FULL VIEW (like the maimai
    // reference), not hidden under the cover. ~34..50.
    readonly property int cardRevealStart:  pvPreviewMode ? pvCardRevealStart : 34
    property int wipeMergeOffsetFrames: 75
    property int wipeRevealOffsetFrames: 131
    readonly property int mergeFrame: cycle2Start + wipeMergeOffsetFrames
    readonly property int revealStart: cycle2Start + wipeRevealOffsetFrames
    readonly property int durationFrames:   cycle2End                // 349 (hand-off == cycle2End)

    function clamp(v, lo, hi) { return Math.max(lo, Math.min(hi, v)) }
    function easeOutCubic(t)  { t = clamp(t, 0, 1); return 1 - Math.pow(1 - t, 3) }

    // Ease-out dissolve that plays as the cover clears, hold, then hard-cut out
    // behind cycle 2 so the card/backdrop give way to the chart.
    function cardOpacity() {
        if (pvPreviewMode) return 0.0               // no blurred backdrop in the PV preview
        if (frame < cardStartAbs) return 0.0
        if (frame < cardStartAbs + cardRevealFrames)
            return easeOutCubic((frame - cardStartAbs) / cardRevealFrames)
        if (frame < mergeFrame) return 1.0
        return 0.0
    }

    // Classic uses an opaque backdrop. Preview styles show the live stage below.
    function baseOpacity() {
        if (stagePreviewHold && (pvPreviewVideoUnderlay || chartPreviewMode)) return 0.0
        return frame < revealStart ? 1.0 : 0.0
    }

    // PV preview opening: the PV (or its still fallback) fades in from black;
    // the card pops in on top of it.
    function pvFadeCoverOpacity() {
        if (!pvPreviewMode || chartPreviewMode || stillFrame) return 0.0
        return 1.0 - easeOutCubic(frame / pvFadeInFrames)
    }

    function currentCycleStart() {
        if (frame < cycle1End) return cycle1Start     // [0, 65)
        if (frame < cycle2Start) return -1            // card-alone window
        if (frame < cycle2End) return cycle2Start     // [168, 291)
        return -1
    }

    // ---------- Layers (bottom -> top) ----------
    Rectangle {
        id: blackBase
        anchors.fill: parent
        color: "#000000"
        opacity: root.baseOpacity()
        visible: opacity > 0
    }

    // Seal the plate seam only while it is closed. The moving edges reveal
    // the actual outgoing/incoming picture on either side of this interval.
    Rectangle {
        anchors.fill: parent
        color: root.transitionBaseColor
        visible: root.frame < root.cycle1End
                 || (root.frame >= root.mergeFrame && root.frame < root.revealStart)
    }

    // 1) Blurred 曲绘 background filling the whole 16:9 frame, with a subtle ANIMATED
    //    micro-motion texture (grain/warp/caustic). The texture is applied ONLY to
    //    this backdrop layer (rendered below the card), so the difficulty card is
    //    never affected. Pipeline: jacket -> blur (to texture) -> shader -> draw.
    Image {
        id: bgFill
        anchors.fill: parent
        source: root.pvPreviewMode || root.backgroundSuppressed ? "" : root.effectiveBackdrop
        fillMode: Image.PreserveAspectCrop
        visible: false
        asynchronous: root.asynchronousMedia
        smooth: true
        mipmap: true
    }
    MultiEffect {
        id: blurredBg
        anchors.fill: parent
        source: bgFill
        blurEnabled: root.backdropBlurEnabled
        blur: root.backdropBlurEnabled ? 1.0 : 0.0
        blurMax: 64
        // Captured by blurredTex below (hideSource); not drawn directly.
    }
    ShaderEffectSource {
        id: blurredTex
        anchors.fill: parent
        sourceItem: blurredBg
        live: !root.pvPreviewMode && root.cardOpacity() > 0 && bgFill.status === Image.Ready
        hideSource: true
        visible: false
    }
    ShaderEffect {
        anchors.fill: parent
        property variant source: blurredTex
        property real time: root.frame / Math.max(1, root.fps)
        property real amp: root.bgTexAmp
        property int mode: root.bgTexMode
        opacity: root.cardOpacity()
        visible: opacity > 0 && bgFill.status === Image.Ready
        fragmentShader: "qrc:/src/intro/shaders/bg_texture.frag.qsb"
    }
    Rectangle {
        anchors.fill: parent
        color: root.backdropColor
        opacity: root.backgroundSuppressed ? 0 : root.cardOpacity() * (1.0 - root.clamp(root.pvPreviewBrightness, 0.0, 1.0))
        visible: opacity > 0
    }

    // PV preview without a video underlay: the crisp backdrop image
    // stands in for the PV through the hold.
    Image {
        anchors.fill: parent
        source: root.pvPreviewMode && !root.pvPreviewVideoUnderlay && !root.chartPreviewMode
            && !root.backgroundSuppressed ? root.effectiveBackdrop : ""
        fillMode: Image.PreserveAspectCrop
        visible: root.pvPreviewMode && !root.pvPreviewVideoUnderlay
                 && root.frame < root.mergeFrame && status === Image.Ready
        asynchronous: root.asynchronousMedia
        smooth: true
        mipmap: true
    }

    // Shared background-only dimming for the video underlay and still fallback.
    // Stop at the hard cut so the card, wipe and chart keep their own brightness.
    Rectangle {
        anchors.fill: parent
        color: "#000000"
        opacity: 1.0 - root.clamp(root.pvPreviewBrightness, 0.0, 1.0)
        visible: root.stagePreviewHold && !root.chartPreviewMode && opacity > 0
    }

    Item {
        objectName: "introDropSlot"
        anchors.centerIn: parent
        width: root.dropViewport.width
        height: root.dropViewport.height
        visible: root.stagePreviewHold && !root.chartPreviewMode
    }

    // PV-preview fade-in: black over the PV underneath (below the card, so the
    // card's own pop-in reads at full strength).
    Rectangle {
        anchors.fill: parent
        color: "#000000"
        opacity: root.pvFadeCoverOpacity()
        visible: opacity > 0
    }

    // 2) Live banner card, centered at a square the height of the frame,
    //    floating on the backdrop. Renders transparent (template flag), so the
    //    blurred backdrop shows around it. The transparent-mode card can't draw
    //    its own shadow, so the optional halo is a layer effect here, built from
    //    the template's cardShadow block (card-native px, scaled to this card) —
    //    the same halo the cover composer draws.
    function cardShadowValue(key, fallback) {
        var s = (bannerTemplateData && bannerTemplateData.cardShadow) || {}
        return s[key] !== undefined ? s[key] : fallback
    }
    readonly property real cardPxPerNative: {
        var c = (bannerTemplateData && bannerTemplateData.card) || {}
        return cardImg.height * (c.heightRatio !== undefined ? c.heightRatio : 0.78)
            / (c.nativeHeight !== undefined ? c.nativeHeight : 636)
    }

    MaimaiBannerCard {
        id: cardImg
        x: root.chartPreviewMode ? parent.width * 0.25 - width * 0.5 : (parent.width - width) * 0.5
        y: (parent.height - height) * 0.5
        height: Math.min(parent.height, parent.width * (root.chartPreviewMode ? 0.5 : 1))
        width: height
        frame: root.frame
        fps: root.fps
        asynchronousMedia: root.asynchronousMedia
        externalTemplate: root.bannerTemplateData
        jacketImage: root.backgroundImage
        logoImage: root.logoImage
        trackOverrides: root.bannerTrack
        // The card reveals via a STAGGERED per-part fade-in (frame -> jacket ->
        // level -> text), driven internally from cardRevealStart (AFTER the wipe
        // clears, so it's in view). The chart-preview card shares the stage fade below.
        revealStartFrame: root.chartPreviewMode || (root.pvPreviewMode && root.stillFrame) ? -1 : root.cardRevealStart
        opacity: ((root.chartPreviewMode || root.frame >= root.cardRevealStart || (root.pvPreviewMode && root.stillFrame))
                  && root.frame < root.mergeFrame)
                 ? (root.cardDimmed ? 0.3 : 1.0)
                 : 0.0
        visible: opacity > 0
        layer.enabled: root.cardShadowEnabled
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowColor: root.cardShadowValue("color", "#B8000000")
            blurMax: Math.max(2, Math.round(root.cardShadowValue("blurMax", 48) * root.cardPxPerNative))
            shadowBlur: root.cardShadowValue("blur", 0.8)
            shadowScale: root.cardShadowValue("scale", 1.02)
            shadowVerticalOffset: root.cardShadowValue("offsetY", 5.3) * root.cardPxPerNative
        }
    }

    // The chart-preview opening fades up as one scene.
    Rectangle {
        anchors.fill: parent
        color: "black"
        opacity: {
            if (!root.chartPreviewMode || root.stillFrame) return 0
            const t = root.clamp(root.frame / root.pvFadeInFrames, 0, 1)
            return 1 - t * t * (3 - 2 * t)
        }
        visible: opacity > 0
    }

    MaimaiTransition {
        id: transition
        // The split layout follows the viewport, but all wipe layers share one native canvas.
        width: layerW
        height: layerH
        anchors.centerIn: parent
        anchors.alignWhenCentered: false
        scale: Math.max(root.width / width, root.height / height)
        assetsRoot: "qrc:/intro/assets"
        asynchronousMedia: root.asynchronousMedia
        frame: root.frame
        cycleStartFrame: root.currentCycleStart()
        enterTrimFrames: root.frame < root.cycle1End ? root.cycle1EnterTrim : 0
        cycleSpanFrames: root.frame < root.cycle1End ? root.cycle1SpanFrames : root.cycle2SpanFrames
        fps: root.fps
    }
}
