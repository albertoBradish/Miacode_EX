#include "app/services/ChartLibraryFiles.h"
#include "app/services/ChartFileSafety.h"
#include "app/services/AutomaticChartPreparation.h"
#include "core/chart/document/SimaiDocument.h"
#include "core/chart/document/SimaiTimingMetadata.h"
#include "core/chart/parser/SimaiParser.h"
#include "core/chart/transform/ChartNormalization.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStringDecoder>
#include <QThread>
#include <cmath>

namespace miacode::library {
namespace {
bool fail(QString* error, const QString& message) { if (error) *error = message; return false; }
bool write(const QString& path, const QByteArray& bytes, QString* error, bool* commitFailed = nullptr)
{
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
        return fail(error, qtTrId("library.save_failed").arg(path, file.errorString()));
    if (!file.commit()) {
        if (commitFailed) *commitFailed = true;
        return fail(error, qtTrId("library.save_failed").arg(path, file.errorString()));
    }
    return true;
}
QJsonArray journalFiles(const QVector<Change>& changes)
{
    QJsonArray files;
    for (const auto& change : changes) files.append(QJsonObject{{"path", change.path},
        {"before", QString::fromLatin1(digest(change.before).toHex())},
        {"after", QString::fromLatin1(digest(change.after).toHex())}, {"backup", change.backup}});
    return files;
}
bool journal(const QString& path, const QJsonArray& files, int written, const QString& state, QString* error)
{
    QJsonObject record{{"schema", 1}, {"state", state}, {"written", written}, {"files", files}};
    if (state == QLatin1String("prepared")) record.insert("progressFile", path + ".progress");
    return write(path, QJsonDocument(record).toJson(QJsonDocument::Compact), error);
}
}
QByteArray digest(const QByteArray& bytes) { return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256); }
bool withinRoot(const QString& root, const QString& path)
{
    const QString canonicalRoot = QFileInfo(root).canonicalFilePath();
    const QFileInfo file(path);
    const QString canonical = file.canonicalFilePath();
    if (canonicalRoot.isEmpty() || canonical.isEmpty() || file.isSymLink() || !file.isFile()) return false;
#ifdef Q_OS_WIN
    constexpr auto sensitivity = Qt::CaseInsensitive;
#else
    constexpr auto sensitivity = Qt::CaseSensitive;
#endif
    return canonical.startsWith(canonicalRoot + QLatin1Char('/'), sensitivity)
        && QDir::cleanPath(file.absoluteFilePath()).compare(canonical, sensitivity) == 0;
}
bool read(const QString& path, QByteArray* bytes, QString* error)
{
    QFile file(path);
    if (file.size() > kMaximumFileBytes || !file.open(QIODevice::ReadOnly))
        return fail(error, qtTrId("library.read_failed").arg(path));
    *bytes = file.read(kMaximumFileBytes + 1);
    if (bytes->size() > kMaximumFileBytes || file.error() != QFileDevice::NoError)
        return fail(error, qtTrId("library.read_changed").arg(path));
    return true;
}
bool decode(const QByteArray& bytes, QString* text, QString* error)
{
    QStringDecoder decoder(QStringDecoder::Utf8);
    *text = decoder(bytes);
    if (decoder.hasError()) return fail(error, qtTrId("library.invalid_utf8"));
    if (text->startsWith(QChar(0xfeff))) text->remove(0, 1);
    text->replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    return true;
}
QByteArray encode(const QString& text, const QByteArray& original)
{
    QString normalized = text;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    if (original.contains("\r\n")) normalized.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
    return (original.startsWith("\xef\xbb\xbf") ? QByteArray("\xef\xbb\xbf") : QByteArray()) + normalized.toUtf8();
}
bool normalize(const QByteArray& original, QByteArray* output, QString* error,
               const chart_transform::ChartNormalizationOptions& options)
{
    QString text;
    if (!decode(original, &text, error)) return false;
    const auto document = SimaiDocument::fromText(text);
    const auto timing = simai::buildTimingMetadata(document);
    const QRegularExpression fields(QStringLiteral("^&([^=\\r\\n]+)="), QRegularExpression::MultilineOption);
    struct Span { QString key; int begin; int end; };
    QVector<Span> spans;
    auto matches = fields.globalMatch(text);
    while (matches.hasNext()) {
        const auto match = matches.next();
        if (!spans.isEmpty()) spans.last().end = match.capturedStart();
        spans.append({match.captured(1), int(match.capturedEnd()), int(text.size())});
    }
    QSet<QString> seen;
    for (const auto& span : spans) {
        if (seen.contains(span.key)) return fail(error, qtTrId("library.duplicate_keys").arg(span.key));
        seen.insert(span.key);
    }
    for (auto it = spans.crbegin(); it != spans.crend(); ++it) {
        if (!QRegularExpression(QStringLiteral("^inote_[1-7]$")).match(it->key).hasMatch()) continue;
        const QString chart = text.mid(it->begin, it->end - it->begin);
        if (chart.trimmed().isEmpty()) continue;
        const auto report = SimaiParser::buildValidationReport(chart, SimaiValidationLocale::English, timing);
        const auto before = SimaiParser::parseForTimeline(chart, timing);
        if (!before.ok || report.errorCount > 0) return fail(error, qtTrId("library.invalid_chart").arg(it->key));
        const auto result = chart_transform::normalizeChartText(chart, timing, options);
        if (!result.ok) return fail(error, result.errorMessage);
        const auto after = SimaiParser::parseForTimeline(result.text, timing);
        if (!after.ok || !automatic_chart::normalizationPreservesGameplay(before, after)
            || !chart_transform::preservesPlaybackMarkers(chart, before, result.text, after))
            return fail(error, qtTrId("library.timing_changed").arg(it->key));
        QString replacement = result.text;
        if (it->end < text.size() && !replacement.endsWith(QLatin1Char('\n'))) replacement += QLatin1Char('\n');
        text.replace(it->begin, it->end - it->begin, replacement);
    }
    *output = encode(text, original);
    return true;
}
bool apply(const QString& root, QVector<Change>* changes, const QString& journalPath, QString* error,
           std::function<bool(int)> canContinue, const QSet<QString>& referenced)
{
    const auto allowed=[&](const QString& p){ return withinRoot(root,p) || (referenced.contains(p) && withinRoot(QFileInfo(p).absolutePath(),p)); };
    QSet<QString> paths;
    for (const auto& change : *changes) {
        if (!allowed(change.path) || paths.contains(change.path))
            return fail(error, qtTrId("library.unsafe_path").arg(change.path));
        paths.insert(change.path);
        QByteArray current;
        if (!read(change.path, &current, error)) return false;
        if (current != change.before) return fail(error, qtTrId("library.changed_externally").arg(change.path));
        const QFileInfo backupDir(QFileInfo(change.path).absoluteDir().filePath(QStringLiteral(".autosave")));
        if (backupDir.isSymLink() || (backupDir.exists() && backupDir.canonicalFilePath() != backupDir.absoluteFilePath()))
            return fail(error, qtTrId("library.backup_redirect"));
    }
    for (auto& change : *changes)
        if (!allowed(change.path) || !chart_file_safety::backupBytes(change.path, change.before, &change.backup, error)) return false;
    const auto files = journalFiles(*changes);
    QDir().mkpath(QFileInfo(journalPath).absolutePath());
    // Keep the manifest immutable during a batch. Each flushed byte records one completed write.
    QFile progress(journalPath + ".progress");
    if (!progress.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return fail(error, qtTrId("library.save_failed").arg(progress.fileName(), progress.errorString()));
    if (!journal(journalPath, files, 0, QStringLiteral("prepared"), error)) {
        progress.remove();
        return false;
    }
    const auto replaceChart = [&](const QString& path, const QByteArray& expected, const QByteArray& next, QString* detail) {
        for (int attempt = 0; ; ++attempt) {
            if (!allowed(path)) return fail(detail, qtTrId("library.unsafe_path").arg(path));
            QByteArray current;
            if (!read(path, &current, detail)) return false;
            if (current != expected) return fail(detail, qtTrId("library.changed_externally").arg(path));
            bool commitFailed = false;
            if (write(path, next, detail, &commitFailed)) {
                if (detail) detail->clear();
                return true;
            }
#ifdef Q_OS_WIN
            // Short-lived file handles can block an atomic replacement on Windows.
            // Recheck the source path and bytes before every retry, including rollback.
            if (commitFailed && attempt < 5) {
                QThread::msleep(20u << attempt);
                continue;
            }
#endif
            return false;
        }
    };
    int written = 0;
    for (const auto& change : *changes) {
        if (canContinue && !canContinue(written)) {
            fail(error, qtTrId("library.write_canceled").arg(written + 1));
            break;
        }
        if (!replaceChart(change.path, change.before, change.after, error)) break;
        ++written;
        if (progress.write("+", 1) != 1 || !progress.flush()) {
            fail(error, qtTrId("library.save_failed").arg(progress.fileName(), progress.errorString()));
            break;
        }
    }
    const bool progressComplete = progress.error() == QFileDevice::NoError && progress.size() == changes->size();
    progress.close();
    if (written == changes->size() && progressComplete
        && journal(journalPath, files, written, QStringLiteral("complete"), error)) {
        progress.remove();
        return true;
    }
    QString rollbackErrors;
    for (int i = written - 1; i >= 0; --i) {
        const auto& change = changes->at(i);
        QString detail;
        if (!replaceChart(change.path, change.after, change.before, &detail))
            rollbackErrors += change.path + QLatin1Char('\n');
    }
    if (journal(journalPath, files, written, rollbackErrors.isEmpty() ? QStringLiteral("rolled_back") : QStringLiteral("recovery_required"), nullptr))
        progress.remove();
    return fail(error, qtTrId("library.batch_stopped").arg(error ? *error : QString(), rollbackErrors));
}
bool undo(const QString& root, const QVector<Change>& changes, const QString& journalPath, QString* error)
{
    QVector<Change> reverse;
    for (const auto& change : changes) reverse.append({change.path, change.after, change.before, {}});
    return apply(root, &reverse, journalPath, error);
}
}
