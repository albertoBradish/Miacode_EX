#include "scintillaquick_validation_access.h"
#include "app/ui/editor/ScintillaDocumentAdapter.h"
#include "editor/SimaiTextEditPolicy.h"
#include "core/chart/ChartPreviewRegion.h"
#include "core/chart/parser/SimaiParser.h"
#include "app/ui/editor/ScintillaDslStyler.h"
#include "app/services/EditorTypography.h"
#include "app/ui/editor/EditorContextMenu.h"
#include "app/ui/editor/EditorSpaceInput.h"

#include <QGuiApplication>
#include <QEventLoop>
#include <QImage>
#include <QFile>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QTextStream>
#include <QTimer>
#include <cstring>
#include <cmath>
#include <memory>

namespace {
using Scintilla::Internal::ScintillaQuick_validation_access;

bool checkFrame(ScintillaQuick_item& editor, const QString& expected, QTextStream& out)
{
    const auto frame = ScintillaQuick_validation_access::capture_cached_frame(editor);
    QString captured;
    for (const auto& line : frame.visual_lines)
        for (const auto& run : line.text_runs) captured += run.text;
    out << "native=" << editor.property("text").toString()
        << " captured=" << captured << " textRect=" << frame.text_rect.width()
        << 'x' << frame.text_rect.height() << " height=" << editor.send(SCI_TEXTHEIGHT, 0)
        << " readonly=" << editor.send(SCI_GETREADONLY) << Qt::endl;
    return editor.property("text").toString() == expected && captured.contains(expected)
        && frame.text_rect.width() > 0 && frame.text_rect.height() > 0;
}

bool testUndoSelection(QTextStream& out)
{
    ScintillaQuick_item editor;
    miacode::ui::ScintillaDocumentAdapter document(editor);
    QObject::connect(&editor, &ScintillaQuick_item::notificationReceived, &editor,
        [&](const ScintillaQuick_notification& notification) {
            const int flags = int(notification.modificationType);
            if (notification.code != Scintilla::Notification::Modified
                || !(flags & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))) return;
            document.applyChange(notification.position,
                flags & SC_MOD_DELETETEXT ? QString::fromUtf8(notification.text).size() : 0,
                flags & SC_MOD_INSERTTEXT ? notification.text : QByteArray{});
        });
    const QString original = QStringLiteral("中文😀(120){4}1,2,3,4,");
    const int start = original.indexOf(QStringLiteral("1,2,"));
    const int end = start + 4;
    const auto selectionMatches = [&](int anchor, int caret) {
        return editor.send(SCI_GETANCHOR) == document.bytePosition(anchor)
            && editor.send(SCI_GETCURRENTPOS) == document.bytePosition(caret);
    };
    document.activate(QStringLiteral("difficulty:5"), original);
    editor.send(SCI_SETSELECTION, document.bytePosition(end), document.bytePosition(start));
    editor.send(SCI_CLEAR);
    const QString deleted = document.text();
    document.activate(QStringLiteral("difficulty:6"), QStringLiteral("7,8,"));
    document.activate(QStringLiteral("difficulty:5"), deleted);
    document.undo();
    if (document.text() != original || !selectionMatches(start, end)) {
        out << "undo deletion did not restore text and its selection after switching difficulties" << Qt::endl;
        return false;
    }
    editor.send(SCI_SETSELECTION, document.bytePosition(start), document.bytePosition(end));
    editor.sends(SCI_REPLACESEL, 0, "A1,");
    document.undo();
    if (document.text() != original || !selectionMatches(end, start)) {
        out << "undo replacement did not restore the reversed selection" << Qt::endl;
        return false;
    }
    editor.send(SCI_REDO);
    if (document.text() != QString(original).replace(start, end - start, QStringLiteral("A1,"))) {
        out << "selection restoration broke redo" << Qt::endl;
        return false;
    }
    document.undo();
    editor.send(SCI_SETSELECTION, document.bytePosition(end), document.bytePosition(start));
    editor.send(SCI_BEGINUNDOACTION);
    editor.send(SCI_SETTARGETSTART, document.bytePosition(start));
    editor.send(SCI_SETTARGETEND, document.bytePosition(end));
    editor.sends(SCI_REPLACETARGET, 6, "8,7,6,");
    editor.send(SCI_ADDUNDOACTION, 42, 0);
    editor.send(SCI_ENDUNDOACTION);
    editor.send(SCI_SETSELECTION, document.bytePosition(start + 6), document.bytePosition(start));
    document.undo();
    if (document.text() != original || !selectionMatches(start, end)) {
        out << "undo grouped range transform did not restore its original selection" << Qt::endl;
        return false;
    }
    editor.send(SCI_SETEMPTYSELECTION, document.bytePosition(end));
    QKeyEvent key(QEvent::KeyPress, Qt::Key_5, Qt::NoModifier, QStringLiteral("5"));
    QCoreApplication::sendEvent(&editor, &key);
    document.undo();
    if (document.text() != original || !selectionMatches(end, end)) {
        out << "plain typing undo changed the normal caret behavior" << Qt::endl;
        return false;
    }
    const auto edit = miacode::editor::planTimelineCommentEdit(original, start + 2, false, QStringLiteral("换手🎵"));
    if (!edit.consumed || !edit.transaction.hasEdit) return false;
    const auto& tx = edit.transaction;
    const QByteArray bytes = tx.replacementText.toUtf8();
    editor.send(SCI_BEGINUNDOACTION);
    editor.send(SCI_SETTARGETSTART, document.bytePosition(tx.replacementStart));
    editor.send(SCI_SETTARGETEND, document.bytePosition(tx.replacementEnd));
    editor.sends(SCI_REPLACETARGET, bytes.size(), bytes.constData());
    editor.send(SCI_ENDUNDOACTION);
    const QString commented = document.text();
    document.undo();
    if (!commented.contains(QStringLiteral("1,|换手🎵\n2,")) || document.text() != original) return false;
    editor.send(SCI_REDO);
    if (document.text() != commented) return false;
    // Exercise actual Scintilla byte selections, including a backwards drag
    // across CRLF after multi-byte text, before any preview result exists.
    const QString chart = QStringLiteral("(120){4}1,2,|| \u4e2d\u6587\U0001F3B5\r\n"
        "3h[4:1],,  ,4/5,\r\n||Drop\r\n||Vig\r\n6,\r\n||Drop\r\n||Vig\r\n7,\r\nE");
    document.activate(QStringLiteral("difficulty:4"), chart);
    const auto before = SimaiParser::parseForTimeline(chart);
    const auto mark = [&](int anchor, int caret, const QString& expected) {
        editor.send(SCI_SETSELECTION, document.bytePosition(caret), document.bytePosition(anchor));
        miacode::ui::prepareEditorContextMenu(editor, QPointF(300, 125));
        const auto start = document.utf16Position(editor.send(SCI_GETSELECTIONSTART));
        const auto finish = document.utf16Position(editor.send(SCI_GETSELECTIONEND));
        const auto grid = SimaiParser::parseGrid(document.text());
        auto doc = SimaiDocument::createEmpty();
        doc.ensureDifficulty(4).chart = document.text();
        const auto occupied = miacode::chart_preview::readDropRegions(doc, 4, &grid);
        const auto drop = miacode::chart_preview::planDropEdit(document.text(), grid, occupied, 0, 0, start, finish);
        if (!drop) return false;
        const QByteArray replacement = drop->replacement.toUtf8();
        editor.send(SCI_BEGINUNDOACTION);
        editor.send(SCI_SETTARGETSTART, document.bytePosition(drop->begin));
        editor.send(SCI_SETTARGETEND, document.bytePosition(drop->end));
        editor.sends(SCI_REPLACETARGET, replacement.size(), replacement.constData());
        editor.send(SCI_ENDUNDOACTION);
        const QString marked = document.text();
        const auto after = SimaiParser::parseForTimeline(marked);
        if (!marked.contains(expected) || after.noteMarkers.size() != before.noteMarkers.size()
            || after.endSecond != before.endSecond || marked.count(QStringLiteral("||Drop")) != 4) return false;
        for (qsizetype i = 0; i < before.noteMarkers.size(); ++i) {
            const auto& a = before.noteMarkers[i];
            const auto& b = after.noteMarkers[i];
            if (a.second != b.second || a.endSecond != b.endSecond || a.type != b.type || a.lane != b.lane) return false;
        }
        document.undo();
        if (document.text() != chart) return false;
        editor.send(SCI_REDO);
        if (document.text() != marked) return false;
        document.undo();
        return document.text() == chart;
    };
    for (bool vig : {false, true}) {
        auto doc = SimaiDocument::createEmpty();
        doc.ensureDifficulty(4).chart = document.text();
        const auto actions = miacode::chart_preview::planTimelineActions(doc, 4, 0.52, 0, 0);
        const auto& point = vig ? actions.vig : actions.drop;
        if (!point || point->begin != point->end) return false;
        const auto bytes = point->replacement.toUtf8();
        editor.send(SCI_BEGINUNDOACTION);
        editor.send(SCI_SETTARGETSTART, document.bytePosition(point->begin));
        editor.send(SCI_SETTARGETEND, document.bytePosition(point->end));
        editor.sends(SCI_REPLACETARGET, bytes.size(), bytes.constData());
        editor.send(SCI_ENDUNDOACTION);
        const auto inserted = document.text();
        const auto marker = vig ? QStringLiteral("||Vig\r\n") : QStringLiteral("||Drop\r\n");
        if (inserted != QString(chart).insert(chart.indexOf(QStringLiteral("2,")),
                QStringLiteral("\r\n") + marker)) return false;
        document.undo();
        if (document.text() != chart) return false;
        editor.send(SCI_REDO);
        if (document.text() != inserted) return false;
        document.undo();
    }
    const int startTap = chart.indexOf(QStringLiteral("2,"));
    const int hold = chart.indexOf(QStringLiteral("3h"));
    const int rest = chart.indexOf(QStringLiteral(",  ,"));
    const int chord = chart.indexOf(QStringLiteral("4/5"));
    if (!mark(startTap, startTap + 1, QStringLiteral("||Drop\r\n2,|| \u4e2d\u6587\U0001F3B5\r\n||Drop\r\n"))
        || !mark(hold + 4, startTap, QStringLiteral("3h[4:1],\r\n||Drop\r\n,"))
        || !mark(rest, rest + 4, QStringLiteral("||Drop\r\n,  ,\r\n||Drop"))
        || !mark(chord + 2, chord + 1, QStringLiteral("||Drop\r\n4/5,\r\n||Drop"))) return false;
    document.activate(QStringLiteral("difficulty:5"), commented);
    document.activate(QStringLiteral("difficulty:4"), chart);
    if (!mark(hold + 6, hold + 3, QStringLiteral("||Drop\r\n3h[4:1],\r\n||Drop"))) return false;
    out << "undo selection and timeline comment checks passed" << Qt::endl;
    return true;
}

bool testEditor(QTextStream& out, const QString& capturePath)
{
    QQuickWindow window;
    window.resize(800, 600);
    ScintillaQuick_item editor(window.contentItem());
    editor.setPosition({40, 50});
    editor.setSize({700, 500});
    miacode::ui::ScintillaDocumentAdapter document(editor);
    miacode::ui::ScintillaDslStyler styler(editor, document);
    QObject::connect(&editor, &ScintillaQuick_item::notificationReceived, &editor,
        [&](const ScintillaQuick_notification& notification) {
            const int flags = int(notification.modificationType);
            if (notification.code != Scintilla::Notification::Modified
                || !(flags & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))) return;
            document.applyChange(notification.position,
                flags & SC_MOD_DELETETEXT ? QString::fromUtf8(notification.text).size() : 0,
                flags & SC_MOD_INSERTTEXT ? notification.text : QByteArray{});
        });

    const QFont font(QStringLiteral("Consolas"), 11);
    editor.setProperty("font", font);
    const QVariantMap palette{
        {"text", QColor(Qt::white)}, {"background", QColor(32, 32, 32, 185)},
        {"lineNumber", QColor(Qt::gray)}, {"accent", QColor(Qt::cyan)},
        {"keyword", QColor(Qt::green)}, {"duration", QColor(Qt::yellow)},
        {"comment", QColor(Qt::gray)}, {"error", QColor(Qt::red)},
        {"warning", QColor(Qt::yellow)}, {"follow", QColor(Qt::blue)},
        {"currentLine", QColor(80, 80, 80, 40)}, {"selection", QColor(80, 80, 120, 60)},
        {"followOpacity", 0.2}};
    editor.setProperty("editorColors", palette);
    editor.setProperty("sceneBackgroundColor", palette.value("background"));
    styler.setAppearance(font, palette);
    const QString initial = QStringLiteral("(120){4}1,2,3,4,");
    document.activate(QStringLiteral("difficulty:5"), initial);
    styler.reset();
    styler.style();
    if (!checkFrame(editor, initial, out)) return false;

    // Drag backwards through the native control, then open the menu outside
    // the selection just as the bridge does on a right-button press.
    const auto pointAt = [&](int byte) {
        return QPointF(editor.send(SCI_POINTXFROMPOSITION, 0, byte),
            editor.send(SCI_POINTYFROMPOSITION, 0, byte) + editor.send(SCI_TEXTHEIGHT, 0) * 0.5);
    };
    const auto dragFrom = pointAt(15);
    const auto dragTo = pointAt(10);
    QMouseEvent press(QEvent::MouseButtonPress, dragFrom, dragFrom,
        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove, dragTo, dragTo, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, dragTo, dragTo,
        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&editor, &press);
    QCoreApplication::sendEvent(&editor, &move);
    QCoreApplication::sendEvent(&editor, &release);
    miacode::ui::prepareEditorContextMenu(editor, QPointF(650, 400));
    const int dragAnchor = document.utf16Position(editor.send(SCI_GETANCHOR));
    const int dragCaret = document.utf16Position(editor.send(SCI_GETCURRENTPOS));
    if (dragAnchor <= dragCaret || !miacode::chart_preview::planDropEdit(document.text(),
            SimaiParser::parseGrid(document.text()), {}, 0, 0, dragAnchor, dragCaret)) {
        out << "native backwards drag did not yield a usable Drop edit" << Qt::endl;
        return false;
    }
    editor.send(SCI_SETEMPTYSELECTION, 0);

    const QByteArray syntaxSample("(180){4}1,2x-5>7^1[8:1],3b,4h[4:1],ABCDE,<HS*2>, ||b>");
    document.activate(QStringLiteral("difficulty:5"), QString::fromUtf8(syntaxSample));
    styler.reset();
    styler.style();
    for (char ch : QByteArray("x->^bhABCDE")) {
        if (editor.send(SCI_GETSTYLEAT, syntaxSample.indexOf(ch)) != 5) return false;
    }
    if (editor.send(SCI_GETSTYLEAT, syntaxSample.indexOf('[')) != 2
        || editor.send(SCI_GETSTYLEAT, syntaxSample.indexOf('H')) != 6
        || editor.send(SCI_GETSTYLEAT, syntaxSample.lastIndexOf('b')) != 3) return false;
    const QString commented = QStringLiteral("1-5[4:1]~[track=0:l|0.5:r],|提示🎵,\n|| 3/4\n2,");
    document.activate(QStringLiteral("difficulty:5"), commented);
    styler.reset();
    styler.style();
    if (editor.send(SCI_GETSTYLEAT, document.bytePosition(commented.indexOf(u'|'))) == 3
        || editor.send(SCI_GETSTYLEAT, document.bytePosition(commented.indexOf(QStringLiteral("提示")))) != 3
        || editor.send(SCI_GETSTYLEAT, document.bytePosition(commented.lastIndexOf(u'2'))) != 5
        || styler.bookmarks().size() != 1) return false;
    document.activate(QStringLiteral("difficulty:5"), initial);
    styler.reset();
    styler.style();

    editor.send(SCI_GOTOPOS, editor.send(SCI_GETLENGTH));
    QKeyEvent key(QEvent::KeyPress, Qt::Key_5, Qt::NoModifier, QStringLiteral("5"));
    QCoreApplication::sendEvent(&editor, &key);
    styler.invalidate(0, 0);
    styler.style();
    if (!checkFrame(editor, initial + QLatin1Char('5'), out)
        || document.text() != initial + QLatin1Char('5')) return false;

    document.activate(QStringLiteral("difficulty:6"), QStringLiteral("7,8,"));
    styler.reset();
    styler.style();
    if (!checkFrame(editor, QStringLiteral("7,8,"), out)) return false;
    document.activate(QStringLiteral("difficulty:5"), initial + QLatin1Char('5'));
    styler.reset();
    styler.style();
    if (!checkFrame(editor, initial + QLatin1Char('5'), out)) return false;
    styler.follow(true, 0, 7);
    editor.send(SCI_SETSELECTION, 10, 2);
    if (!checkFrame(editor, initial + QLatin1Char('5'), out)) return false;

    const auto anchorBefore = editor.send(SCI_GETANCHOR);
    const auto caretBefore = editor.send(SCI_GETCURRENTPOS);
    const auto undoBefore = editor.send(SCI_CANUNDO);
    for (const auto& point : {QPointF(700, 400), QPointF(130, 10)}) {
        miacode::ui::prepareEditorContextMenu(editor, point);
        if (editor.send(SCI_GETANCHOR) != anchorBefore || editor.send(SCI_GETCURRENTPOS) != caretBefore
            || editor.send(SCI_CANUNDO) != undoBefore) {
            out << "context menu lost the existing selection" << Qt::endl;
            return false;
        }
    }
    editor.send(SCI_SETEMPTYSELECTION, 0);
    const QPointF caretTarget(editor.send(SCI_POINTXFROMPOSITION, 0, 6),
                              editor.send(SCI_POINTYFROMPOSITION, 0, 6) + 1);
    miacode::ui::prepareEditorContextMenu(editor, caretTarget);
    if (editor.send(SCI_GETCURRENTPOS) != 6 || !editor.send(SCI_GETSELECTIONEMPTY)) {
        out << "context menu without selection did not move the caret" << Qt::endl;
        return false;
    }
    editor.send(SCI_SETSELECTION, caretBefore, anchorBefore);
    const QFont changedFont = miacode::editor_typography::resolveFont(
        QFontDatabase::systemFont(QFontDatabase::GeneralFont).family(), 17);
    editor.setProperty("font", changedFont);
    styler.setAppearance(changedFont, palette);
    if (editor.send(SCI_GETANCHOR) != anchorBefore || editor.send(SCI_GETCURRENTPOS) != caretBefore
        || editor.send(SCI_CANUNDO) != undoBefore || document.text() != initial + QLatin1Char('5')) {
        out << "font change lost editor state" << Qt::endl;
        return false;
    }

    QEventLoop loop;
    QObject::connect(&window, &QQuickWindow::frameSwapped, &loop, &QEventLoop::quit);
    QTimer::singleShot(2000, &loop, &QEventLoop::quit);
    window.show();
    loop.exec();
    styler.follow(false, 0, 0);
    editor.send(SCI_SETEMPTYSELECTION, 0);
    window.requestUpdate();
    QTimer::singleShot(2000, &loop, &QEventLoop::quit);
    loop.exec();
    styler.follow(true, 0, 7);
    editor.send(SCI_SETSELECTION, 10, 2);
    window.requestUpdate();
    QTimer::singleShot(2000, &loop, &QEventLoop::quit);
    loop.exec();
    const QImage image = window.grabWindow();
    if (!capturePath.isEmpty()) image.save(capturePath);
    int glyphPixels = 0;
    for (int y = 50; y < qMin(100, image.height()); ++y)
        for (int x = 100; x < qMin(500, image.width()); ++x) {
            const QColor pixel = image.pixelColor(x, y);
            if (pixel.green() > pixel.red() + 40 && pixel.green() > pixel.blue() + 40)
                ++glyphPixels;
        }
    out << "image=" << image.width() << 'x' << image.height()
        << " glyphPixels=" << glyphPixels << Qt::endl;
    return glyphPixels > 10;
}

bool testLineNumberMargin(QTextStream& out)
{
    QQuickWindow window;
    ScintillaQuick_item editor(window.contentItem());
    editor.setSize({700, 500});
    miacode::ui::ScintillaDocumentAdapter document(editor);
    miacode::ui::ScintillaDslStyler styler(editor, document);
    document.activate(QStringLiteral("margin-probe"), QStringLiteral("(120){4}1,\n\n|| comment\n2,"));
    styler.reset();
    styler.style();
    ScintillaQuick_validation_access::capture_cached_frame(editor);

    int clicks = 0;
    int clickedLine = -1;
    int clickedMargin = -1;
    QObject::connect(&editor, &ScintillaQuick_item::marginClicked, &editor,
        [&](Scintilla::Position position, Scintilla::KeyMod, int margin) {
            ++clicks;
            clickedLine = editor.send(SCI_LINEFROMPOSITION, position) + 1;
            clickedMargin = margin;
        });
    const auto click = [&](qreal x, int line) {
        const int position = editor.send(SCI_POSITIONFROMLINE, line - 1);
        const qreal y = editor.send(SCI_POINTYFROMPOSITION, 0, position)
            + editor.send(SCI_TEXTHEIGHT, line - 1) / 2.0;
        const QPointF point(x, y);
        QMouseEvent press(QEvent::MouseButtonPress, point, point,
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, point, point,
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&editor, &press);
        QCoreApplication::sendEvent(&editor, &release);
    };
    const int numberWidth = editor.send(SCI_GETMARGINWIDTHN, 0);
    const int bookmarkWidth = editor.send(SCI_GETMARGINWIDTHN, 1);
    bool passed = numberWidth > 0 && bookmarkWidth > 0;
    for (int line : {1, 2, 3, 4}) {
        const int previousClicks = clicks;
        click(numberWidth / 2.0, line);
        passed &= clicks == previousClicks + 1 && clickedMargin == 0 && clickedLine == line;
    }
    const int previousClicks = clicks;
    click(numberWidth + bookmarkWidth / 2.0, 3);
    passed &= clicks == previousClicks + 1 && clickedMargin == 1 && clickedLine == 3;
    out << "line_number_margin=" << (passed ? "PASS" : "FAIL")
        << " clicks=" << clicks << " last_margin=" << clickedMargin
        << " last_line=" << clickedLine << Qt::endl;
    return passed;
}

bool testSpaceFocus(QTextStream& out)
{
    using Guard = miacode::editor::SpaceInputGuard;
    using Action = Guard::Action;
    QQuickWindow window;
    window.resize(480, 320);
    QQuickItem panel(window.contentItem());
    QQuickItem outside(window.contentItem());
    ScintillaQuick_item editor(&panel);
    editor.setSize({400, 260});
    editor.sends(SCI_SETTEXT, 0, "1,2,3,");
    window.show();
    window.requestActivate();
    editor.forceActiveFocus();
    QCoreApplication::processEvents();
    Guard guard;
    qint64 now = 0;
    const auto press = [&](QStringView selection = {}, bool enabled = true, bool repeat = false) {
        return miacode::ui::editorSpaceAction(editor, guard, enabled, selection, now += 400, repeat);
    };
    editor.send(SCI_SETEMPTYSELECTION, 1);
    bool ok = press() == Action::TogglePlayback && press({}, false) == Action::Insert;
    editor.send(SCI_SETSEL, 0, 1);
    ok &= press(u"1") == Action::Insert && press(u"1", true, true) == Action::Ignore && !guard.unlocked();
    panel.forceActiveFocus();
    ok &= window.activeFocusItem() == &panel && press(u"1") == Action::TogglePlayback;
    outside.forceActiveFocus();
    ok &= window.activeFocusItem() == &outside && press(u"1") == Action::TogglePlayback;
    editor.forceActiveFocus();
    ok &= press() == Action::TogglePlayback;
    editor.send(SCI_SETSEL, 2, 3);
    editor.send(SCI_SETREADONLY, 1);
    ok &= press(u"2") == Action::TogglePlayback;
    editor.send(SCI_SETREADONLY, 0);
    ok &= press(u"2") == Action::Insert;
    QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "));
    QCoreApplication::sendEvent(&window, &space);
    ok &= editor.property("text").toString() == QStringLiteral("1, ,3,") && press() == Action::TogglePlayback;
    editor.send(SCI_SELECTALL);
    ok &= press(u"1, ,3,") == Action::TogglePlayback;
    for (const auto token : {u"  ", u"1/5", u"15", u"1`5", u"1 5", u"1\r\n2"}) {
        editor.sends(SCI_SETTEXT, 0, QString::fromUtf16(token).toUtf8().constData());
        editor.send(SCI_SELECTALL);
        ok &= press(token) == Action::TogglePlayback;
    }
    editor.sends(SCI_SETTEXT, 0, "1-5[4:1]");
    editor.send(SCI_SELECTALL);
    ok &= press(u"1-5[4:1]") == Action::Insert;
    out << "space_guard_focus=" << (ok ? "PASS" : "FAIL") << Qt::endl;
    return ok;
}

bool testEditorWindowReparent(QTextStream& out)
{
    QQuickWindow mainWindow;
    QQuickWindow floatingWindow;
    mainWindow.resize(440, 320);
    floatingWindow.resize(440, 320);
    floatingWindow.setTransientParent(&mainWindow);
    ScintillaQuick_item editor(mainWindow.contentItem());
    editor.setSize({400, 260});
    editor.sends(SCI_SETTEXT, 0, "(120){4}1,");
    editor.send(SCI_EMPTYUNDOBUFFER);
    editor.send(SCI_BEGINUNDOACTION);
    editor.sends(SCI_APPENDTEXT, 2, "2,");
    editor.send(SCI_ENDUNDOACTION);
    editor.send(SCI_GOTOPOS, editor.send(SCI_GETLENGTH));

    mainWindow.show();
    floatingWindow.show();
    editor.setParentItem(floatingWindow.contentItem());
    floatingWindow.requestActivate();
    editor.forceActiveFocus();
    QCoreApplication::processEvents();
    QKeyEvent key(QEvent::KeyPress, Qt::Key_3, Qt::NoModifier, QStringLiteral("3"));
    QCoreApplication::sendEvent(&floatingWindow, &key);
    const bool editedInFloat = editor.window() == &floatingWindow
        && editor.property("text").toString() == QStringLiteral("(120){4}1,2,3");

    editor.setParentItem(mainWindow.contentItem());
    editor.send(SCI_UNDO);
    const bool floatEditUndoable = editor.property("text").toString() == QStringLiteral("(120){4}1,2,");
    editor.send(SCI_UNDO);
    const bool mainEditUndoable = editor.window() == &mainWindow
        && editor.property("text").toString() == QStringLiteral("(120){4}1,");
    const bool passed = editedInFloat && floatEditUndoable && mainEditUndoable;
    out << "native_editor_window_reparent=" << (passed ? "PASS" : "FAIL") << Qt::endl;
    return passed;
}

bool testNativeNoteCollectionUndo(QTextStream& out)
{
    ScintillaQuick_item editor;
    const QByteArray before("(120){4}1/2,3,4,\nE");
    const QByteArray after("(120){4}1,,4,\nE");
    editor.sends(SCI_SETTEXT, 0, before.constData());
    editor.send(SCI_EMPTYUNDOBUFFER);
    editor.send(SCI_SETMULTIPLESELECTION, true);
    editor.send(SCI_SETSELECTION, 11, 10);
    editor.send(SCI_ADDSELECTION, 13, 12);
    bool ok = editor.send(SCI_GETSELECTIONS) == 2;
    editor.send(SCI_BEGINUNDOACTION);
    editor.send(SCI_SETTARGETSTART, 0);
    editor.send(SCI_SETTARGETEND, editor.send(SCI_GETLENGTH));
    editor.sends(SCI_REPLACETARGET, after.size(), after.constData());
    editor.send(SCI_SETSELECTION, 10, 10);
    editor.send(SCI_ENDUNDOACTION);
    ok &= editor.property("text").toString().toUtf8() == after;
    editor.send(SCI_UNDO);
    ok &= editor.property("text").toString().toUtf8() == before && !editor.send(SCI_CANUNDO);
    editor.send(SCI_REDO);
    ok &= editor.property("text").toString().toUtf8() == after;
    out << "native_note_collection_single_undo=" << (ok ? "PASS" : "FAIL") << Qt::endl;
    return ok;
}

bool testWindowLayout(QTextStream& out)
{
    QFile source(QStringLiteral(MIACODE_SOURCE_ROOT "/src/app/ui/editor/SourceEditor.qml"));
    if (!source.open(QIODevice::ReadOnly)) return false;
    const QString qml = QString::fromUtf8(source.readAll());
    const int begin = qml.indexOf(QStringLiteral("readonly property int editorRailBaseWidth:"));
    const int end = qml.indexOf(QStringLiteral("readonly property int editorRailDisplayLineCount:"), begin);
    if (begin < 0 || end < begin) return false;
    // Extract the complete rail bindings, including the production scale and
    // scene origin. The overwrite shortcut below them belongs to the workbench.
    const int marginBegin = qml.indexOf(QStringLiteral("property int editorRailSceneRevision:"));
    const int marginEnd = qml.indexOf(QStringLiteral("component EditorScrollThumb:"), marginBegin);
    const int alignBegin = qml.indexOf(QStringLiteral("function alignRailCoordinate("));
    const int alignEnd = qml.indexOf(QStringLiteral("function overviewMarkerTop("), alignBegin);
    if (marginBegin < 0 || marginEnd < marginBegin || alignBegin < 0 || alignEnd < alignBegin) return false;

    qmlRegisterType<ScintillaQuick_item>("EditorProbe", 1, 0, "Editor");
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral(MIACODE_QML_SPEC_IMPORT_ROOT));
    QQmlComponent component(&engine);
    component.setData((QStringLiteral(R"(
import QtQuick
import QtQuick.Controls
import QtQuick.Window
import EditorProbe 1.0
import MiaCode.UI
Item {
    id: root
    width: 700
    height: 500
)") + qml.mid(begin, end - begin)
        + qml.mid(marginBegin, marginEnd - marginBegin)
        + qml.mid(alignBegin, alignEnd - alignBegin) + QStringLiteral(R"(
    Editor {
        objectName: "editor"
        anchors.left: parent.left
        anchors.right: rail.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
    }
    ScrollBar {
        id: rail
        objectName: "rail"
        anchors.right: parent.right
        anchors.rightMargin: root.editorRailRightMargin
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        orientation: Qt.Vertical
        width: root.editorRailWidth
    }
}
)" )).toUtf8(), QUrl());
    std::unique_ptr<QObject> object(component.create());
    if (!object) { out << component.errorString() << Qt::endl; return false; }
    QQuickWindow window;
    auto* root = qobject_cast<QQuickItem*>(object.get());
    root->setParentItem(window.contentItem());
    QCoreApplication::processEvents();
    auto* editor = root->findChild<QQuickItem*>(QStringLiteral("editor"));
    auto* rail = root->findChild<QQuickItem*>(QStringLiteral("rail"));
    out << "mounted_dpr=" << root->property("editorRailDevicePixelRatio").toDouble()
        << " editor_width=" << editor->width() << " rail_width=" << rail->width() << Qt::endl;
    const double ratio = root->property("editorRailDevicePixelRatio").toDouble();
    const int physicalWidth = root->property("editorRailPhysicalWidth").toInt();
    const double rightEdge = (root->property("editorRailSceneX").toDouble() + rail->x() + rail->width()) * ratio;
    const bool passed = std::isfinite(ratio) && ratio > 0 && rail->width() > 0 && editor->width() > 600
        && physicalWidth > 0 && physicalWidth % 3 == 0
        && qAbs(rail->width() * ratio - physicalWidth) < 1e-5
        && qAbs(rail->x() - editor->width()) < 1e-5
        && qAbs(rightEdge - std::round(rightEdge)) < 1e-5;
    root->setParentItem(nullptr);
    return passed;
}
}

int main(int argc, char** argv)
{
    QQuickWindow::setGraphicsApi(argc > 2 && std::strcmp(argv[2], "d3d11") == 0
        ? QSGRendererInterface::Direct3D11 : QSGRendererInterface::Software);
    QGuiApplication app(argc, argv);
    QTextStream out(stdout);
    const bool passed = testUndoSelection(out)
        && testEditor(out, argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString{})
        && testLineNumberMargin(out) && testWindowLayout(out)
        && testSpaceFocus(out) && testEditorWindowReparent(out) && testNativeNoteCollectionUndo(out);
    out << (passed ? "PASS" : "FAIL") << Qt::endl;
    return passed ? 0 : 1;
}
