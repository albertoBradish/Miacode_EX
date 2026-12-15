#pragma once

#include <QDir>
#include <QFileInfo>
#include <QTemporaryFile>

namespace miacode::sticking {

inline constexpr auto chartFileName = "maidata_sticking.txt";

inline QString chartPathForOpen(const QString& path)
{
    if (path.isEmpty()) return {};
    const QFileInfo requested(path);
    if (!requested.isDir()) return requested.absoluteFilePath();
    const QDir directory(requested.absoluteFilePath());
    const QString originalPath = directory.filePath(QStringLiteral("maidata.txt"));
    const QString copyPath = directory.filePath(QLatin1String(chartFileName));
    return !QFileInfo(originalPath).exists() && QFileInfo(copyPath).isFile() ? copyPath : originalPath;
}

inline QString chartCopyPath(const QString& originalPath)
{
    const QFileInfo source(originalPath);
    if (source.fileName().compare(QStringLiteral("maidata.txt"), Qt::CaseInsensitive) != 0) return {};
    return source.absoluteDir().filePath(QLatin1String(chartFileName));
}

inline bool createChartCopy(const QString& copyPath, const QByteArray& source)
{
    if (copyPath.isEmpty()) return false;
    QTemporaryFile file(copyPath + QStringLiteral(".XXXXXX"));
    if (!file.open() || file.write(source) != source.size() || !file.flush() || !file.rename(copyPath))
        return false;
    file.setAutoRemove(false);
    return true;
}

} // namespace miacode::sticking
