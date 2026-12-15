#include "media_tools/media/FfmpegProcess.h"
#include <QProcess>

namespace miacode::media {

ProcessResult runFfmpeg(const QString& ffmpegPath, const QStringList& arguments,
                       const std::atomic_bool& cancelled)
{
    if (cancelled.load()) {
        return {false, {}};
    }

    QProcess process;
    process.setReadChannel(QProcess::StandardError);
    process.setStandardOutputFile(QProcess::nullDevice());
    process.start(ffmpegPath, arguments, QIODevice::ReadOnly);
    if (!process.waitForStarted()) {
        return {false, process.errorString().toUtf8()};
    }

    QByteArray header;
    QByteArray log;
    const auto readLog = [&] {
        const QByteArray chunk = process.readAllStandardError();
        constexpr qsizetype maxHeaderSize = 8 * 1024;
        if (header.size() < maxHeaderSize) {
            header.append(chunk.first(qMin(chunk.size(), maxHeaderSize - header.size())));
        }
        log.append(chunk);
        constexpr qsizetype maxLogSize = 32 * 1024;
        if (log.size() > maxLogSize) {
            log.remove(0, log.size() - maxLogSize);
        }
    };
    while (process.state() != QProcess::NotRunning) {
        if (cancelled.load()) {
            process.kill();
            process.waitForFinished();
            return {false, {}};
        }
        process.waitForReadyRead(100);
        readLog();
    }
    readLog();
    return {process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0, header + log};
}

} // namespace miacode::media
