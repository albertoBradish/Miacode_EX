#pragma once

#include "editor/SpaceInputGuard.h"
#include <scintillaquick/scintillaquick_item.h>
#include <QGuiApplication>
#include <QQuickWindow>
#include <algorithm>

namespace miacode::ui {

inline bool hasFocusedEditorSelection(ScintillaQuick_item& editor, QStringView selection)
{
    // A focused panel, a follow caret or a retained timeline selection is not an edit target.
    auto* window = editor.window();
    if (!window || QGuiApplication::focusWindow() != window || window->activeFocusItem() != &editor
        || !editor.hasActiveFocus() || !editor.isVisible() || !editor.isEnabled()
        || editor.send(SCI_GETREADONLY) || editor.send(SCI_GETSELECTIONS) != 1
        || editor.send(SCI_GETSELECTIONEMPTY)) return false;
    // One Scintilla range can still contain a chord or several timing cells.
    const auto token = selection.trimmed();
    if (token.isEmpty() || selection.contains(u',') || selection.contains(u'\n') || selection.contains(u'\r')
        || token.contains(u'/') || token.contains(u'`')) return false;
    if (std::any_of(token.begin(), token.end(), [](QChar ch) { return ch.isSpace(); })) return false;
    // Packed taps (e.g. 15) own one editable note per lane.
    return token.size() == 1 || !std::all_of(token.begin(), token.end(), [](QChar ch) {
        return ch >= u'1' && ch <= u'8';
    });
}

inline editor::SpaceInputGuard::Action editorSpaceAction(ScintillaQuick_item& item,
    editor::SpaceInputGuard& guard, bool enabled, QStringView activeSelection,
    qint64 milliseconds, bool autoRepeat)
{
    if (!enabled) return editor::SpaceInputGuard::Action::Insert;
    return guard.press(milliseconds, autoRepeat,
        !activeSelection.isEmpty() && hasFocusedEditorSelection(item, activeSelection));
}

} // namespace miacode::ui
