#pragma once

#include <QByteArray>
#include <QStringList>
#include <atomic>

namespace miacode::media {

struct ProcessResult {
    bool ok;
    QByteArray log;
};

ProcessResult runFfmpeg(const QString& ffmpegPath, const QStringList& arguments,
                       const std::atomic_bool& cancelled);

} // namespace miacode::media
