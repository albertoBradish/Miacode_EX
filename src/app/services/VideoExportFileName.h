#pragma once

#include "core/chart/document/SimaiDocument.h"

namespace miacode {

inline QString defaultVideoExportFileName(const SimaiDocument& document, int difficultyId)
{
    QString title = document.title;
    const QString illegal = QStringLiteral("<>:\"/\\|?*");
    const QString fullwidth = QStringLiteral("＜＞：＂／＼｜？＊");
    for (qsizetype i = 0; i < title.size(); ++i) {
        const auto replacement = illegal.indexOf(title.at(i));
        if (replacement >= 0) title[i] = fullwidth.at(replacement);
        else if (title.at(i).unicode() < 0x20) title[i] = QLatin1Char(' ');
    }
    title = title.trimmed();
    return QStringLiteral("%1_%2.mp4").arg(title.isEmpty() ? QStringLiteral("out") : title,
        SimaiDocument::difficultyShortName(difficultyId).replace(':', '_'));
}

} // namespace miacode
