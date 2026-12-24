#pragma once

#include <QStringView>
#include <QString>

#include <optional>

namespace miacode::editor {

bool isBookmarkCommentMarker(QStringView lineText, int markerPosition);

struct BookmarkComment {
    int markerPosition = -1;
    QString title;
    // Empty comments and meter directives are excluded from bookmark edits.
    bool control = false;
};

// Persisted bookmark comments are parsed and rendered here, never in QML.
std::optional<BookmarkComment> parseBookmarkComment(QStringView lineText);
// True for the comment body (everything after the `||`) of a control comment.
bool isControlBookmarkComment(QStringView commentBody);
QString appendBookmarkComment(QStringView lineText, QStringView title);
QString renameBookmarkComment(QStringView lineText, QStringView title);
QString removeBookmarkComment(QStringView lineText);

} // namespace miacode::editor
