#include "app/runtime/shell/ShellHost.h"

#include "app/runtime/Session.h"
#include "app/runtime/document/DocumentSessionHost.h"
#include "app/runtime/export/VideoExportHost.h"
#include "app/runtime/playback/PlaybackCoordinator.h"

#include "common/CrashRecovery.h"
#include "common/DebugLog.h"
#include "common/DebugOptions.h"
#include "common/quick/WindowPresentation.h"

#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QString>

miacode::runtime::ShellHost::ShellHost(::Session& session)
    : session_(session)
{}

void Session::attachRootWindow(QWindow* window)
{
    QCoreApplication::instance()->removeEventFilter(this);
    QObject::disconnect(rootWindowScreenConnection_);
    QObject::disconnect(rootWindowRefreshRateConnection_);
    QObject::disconnect(rootWindowVisibilityConnection_);
    if (auto presentation = miacode::quick::windowPresentation(
            qobject_cast<QQuickWindow*>(rootWindow_.data()))) {
        presentation->setFrameRateRequest(&rootWindowPresentationRequestOwner_, 0.0);
        presentation->setFrameRateRequest(this, 0.0);
    }
    rootWindow_ = window;

    if (window != nullptr) {
        QCoreApplication::instance()->installEventFilter(this);
        const auto bindScreen = [this](QScreen* screen) {
            QObject::disconnect(rootWindowRefreshRateConnection_);
            if (screen != nullptr) {
                rootWindowRefreshRateConnection_ = connect(screen, &QScreen::refreshRateChanged,
                    this, [this] {
                        refreshRootWindowPresentationRequest();
                        refreshPreviewFrameRateTimers();
                    });
            }
            refreshRootWindowPresentationRequest();
            refreshPreviewFrameRateTimers();
        };
        rootWindowScreenConnection_ = connect(window, &QWindow::screenChanged, this,
            bindScreen);
        rootWindowVisibilityConnection_ = connect(window, &QWindow::visibilityChanged,
            this, [this] { refreshRootWindowPresentationRequest(); });
        bindScreen(window->screen());
    }
    refreshRootWindowPresentationRequest();
    if (playback_ != nullptr) playback_->refreshWindowPresentationRequests();
}

void Session::refreshRootWindowPresentationRequest()
{
    auto* root = qobject_cast<QQuickWindow*>(rootWindow_.data());
    auto presentation = miacode::quick::windowPresentation(root);
    if (!presentation) {
        return;
    }
    const bool foreground = QGuiApplication::applicationState() == Qt::ApplicationActive;
    const bool interactive = foreground && root->isVisible() && root->isExposed()
        && root->visibility() != QWindow::Minimized;
    presentation->setFrameRateRequest(
        &rootWindowPresentationRequestOwner_,
        interactive ? presentation->maximumRefreshRate() : 0.0);
}

bool Session::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::ApplicationActivate
        || event->type() == QEvent::ApplicationDeactivate
        || (watched == rootWindow_.data()
            && (event->type() == QEvent::Expose
                || event->type() == QEvent::Show
                || event->type() == QEvent::Hide
                || event->type() == QEvent::WindowStateChange))) {
        refreshRootWindowPresentationRequest();
    }
    if (event->type() == QEvent::ApplicationDeactivate) {
        // Alt+Tab eats the Ctrl release, so leaving the app ends the hold too.
        if (editorSyncController_ != nullptr) {
            editorSyncController_->setTouchPadControlHold(false);
        }
        return false;
    }

    if (event->type() == QEvent::ShortcutOverride
        || event->type() == QEvent::KeyPress
        || event->type() == QEvent::KeyRelease) {
        const auto* keyEvent = static_cast<const QKeyEvent*>(event);
        auto* rootWindow = qobject_cast<QQuickWindow*>(rootWindow_.data());
        QWindow* focusWindow = QGuiApplication::focusWindow();
        // The detached preview is an independent top-level window owned by the QML tree.
        const bool focusOnWorkbench = rootWindow != nullptr
            && (focusWindow == rootWindow
                || (focusWindow != nullptr && (focusWindow->transientParent() == rootWindow
                    || focusWindow == rootWindow->findChild<QWindow*>(
                        QStringLiteral("detachedPreviewWindow")))));
        // Ctrl (Command on macOS) arms touch-pad authoring on the preview from
        // anywhere in the root window, not only from the focused editor: the
        // click it enables lands on the preview, which does not keep the
        // editor focused. This filter only observes — Ctrl shortcuts still run.
        bool controlArmsTouchAuthoring = false;
        const bool workbenchAllowed = rootWindow
            && rootWindow->property("workbenchCommandsAllowed").toBool();
        if (keyEvent->key() == Qt::Key_Control
            && !keyEvent->isAutoRepeat()
            && editorSyncController_ != nullptr) {
            if (event->type() == QEvent::KeyPress) {
                controlArmsTouchAuthoring = previewTouchPadAuthoringShortcutEnabled_
                    && focusOnWorkbench
                    && workbenchAllowed
                    && editorAuthoringContextActive();
                if (controlArmsTouchAuthoring) {
                    editorSyncController_->setTouchPadControlHold(true);
                }
            } else if (event->type() == QEvent::KeyRelease) {
                editorSyncController_->setTouchPadControlHold(false);
            }
        }

        if (focusOnWorkbench && rootWindow->property("disableAltMenuActivation").toBool()
            && keyEvent->key() == Qt::Key_Alt) {
            event->accept();
            return true;
        }
    }

    return false;
}

void Session::setRootWindowFrameGeometry(const QRect& geometry)
{
    rootWindowFrameGeometry_ = geometry;
    setProperty("miacode.quick_root_window_frame_geometry", geometry);
}

bool Session::rootWindowFrameGeometryAvailable() const
{
    return rootWindowFrameGeometry_.isValid();
}

QRect Session::rootWindowFrameGeometry() const
{
    return rootWindowFrameGeometry_;
}

void Session::noteRootWindowReady()
{
    noteQuickShellStartupUiReady();
}

void Session::configureRuntimeDebugOutput()
{
    runtimeDebugOutputEnabled_ = miacode::debug_options::runtimeDebugOutputEnabled();
}

void miacode::runtime::ShellHost::requestShellClose(std::function<void(bool)> onDecided)
{
    QElapsedTimer totalTimer;
    totalTimer.start();
    session_.documents_->requestLeaveAllSongs(
        [this, onDecided = std::move(onDecided), totalTimer](bool canClose) mutable {
            const bool confirmed = canClose && finishShellClose(totalTimer);
            if (onDecided) {
                onDecided(confirmed);
            }
        });
}

bool miacode::runtime::ShellHost::finishShellClose(QElapsedTimer totalTimer)
{
    session_.documents_->cleanupCrashRecoveryForCleanExit();
    miacode::crash_recovery::clearSessionMarker();

    QElapsedTimer savePortableTimer;
    savePortableTimer.start();
    session_.savePortableState();
    miacode::debug_log::appendTimingLine(
        miacode::debug_log::Channel::Runtime,
        QStringLiteral("close_timing/window"),
        QStringLiteral("save_portable_state"),
        savePortableTimer.elapsed());

    QElapsedTimer exportCleanupTimer;
    exportCleanupTimer.start();
    session_.videoExport_->cancelHandOrderPackage();
    session_.videoExport_->clearVideoExportWorkerState();
    miacode::debug_log::appendTimingLine(
        miacode::debug_log::Channel::Runtime,
        QStringLiteral("close_timing/window"),
        QStringLiteral("clear_video_export_worker_state"),
        exportCleanupTimer.elapsed());

    miacode::debug_log::appendTimingLine(
        miacode::debug_log::Channel::Runtime,
        QStringLiteral("close_timing/window"),
        QStringLiteral("confirm_shell_close"),
        totalTimer.elapsed(),
        QStringLiteral("result=confirmed"));
    return true;
}

void miacode::runtime::ShellHost::appendOutput(const QString& scope, const QString& payload) const
{
    if (!session_.runtimeDebugOutputEnabled_) {
        return;
    }
    miacode::debug_log::appendLine(
        miacode::debug_log::Channel::Runtime,
        scope,
        payload);
}
