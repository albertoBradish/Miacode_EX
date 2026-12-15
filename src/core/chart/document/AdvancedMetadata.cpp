#include "core/chart/document/AdvancedMetadata.h"
#include "core/chart/document/SimaiTimingMetadata.h"

#include <QCoreApplication>
#include <QDate>
#include <QHash>
#include <QRegularExpression>
#include <QUrl>
#include <cmath>

namespace miacode::metadata {
QStringList genreNames()
{
    return {QStringLiteral("POPS＆アニメ"), QStringLiteral("niconico＆ボーカロイド"), QStringLiteral("東方Project"),
            QStringLiteral("ゲーム＆バラエティ"), QStringLiteral("オンゲキ＆CHUNITHM"), QStringLiteral("maimai"),
            QStringLiteral("宴会場"), QStringLiteral("SEGA"), QStringLiteral("オリジナル＆ジョイポリス")};
}

QVector<Field> advancedFields(int difficultyId)
{
    QVector<Field> fields{
        {"wholebpm", "metadata.advanced.whole_bpm", "metadata.advanced.timing"},
        {"whole_time_signature", "metadata.reference.meter", "metadata.advanced.timing", {"4/4", "3/4", "6/8", "7/8"}},
        {"demo_seek", "metadata.advanced.demo_start", "metadata.advanced.timing"},
        {"demo_len", "metadata.advanced.demo_length", "metadata.advanced.timing"},
        {"genre", "metadata.advanced.genre", "metadata.advanced.catalog", genreNames()},
        {"cabinet", "metadata.advanced.cabinet", "metadata.advanced.catalog", {"SD", "DX"}},
    };
    if (SimaiDocument::isDifficultyId(difficultyId))
        fields.append({"level_constant_" + QString::number(difficultyId), "metadata.advanced.constant", "metadata.advanced.difficulty"});
    return fields;
}

QString fieldValue(const SimaiDocument& document, const QString& key)
{
    if (key == QLatin1String("miacode_bookmarks")) {
        for (const auto& field : SimaiDocument::parseRawFields(document.toText()))
            if (field.key == key) return field.value;
        return {};
    }
    for (const auto& field : document.extraFields)
        if (field.key.compare(key, Qt::CaseInsensitive) == 0) return field.value;
    return {};
}

QString displayLevelForConstant(const QString& constant)
{
    static const QRegularExpression decimal(QStringLiteral(R"(^(\d+)(?:\.(\d+))?$)"));
    const auto match = decimal.match(constant.trimmed());
    bool ok = false;
    const int level = match.captured(1).toInt(&ok);
    if (!ok || level <= 0) return {};
    const auto fraction = match.capturedView(2);
    const bool plus = !fraction.isEmpty() && fraction.front() >= QLatin1Char('6');
    return QString::number(level) + (plus ? "+" : "");
}

QString validateField(const QString& key, const QString& value)
{
    const QString text = value.trimmed();
    if (text.isEmpty()) return {};
    if (key != QLatin1String("creatorscomment") && (value.contains(QLatin1Char('\n')) || value.contains(QLatin1Char('\r'))))
        return qtTrId("metadata.advanced.single_line");
    if (QRegularExpression(QStringLiteral("(?:^|[\\r\\n])\\s*&[A-Za-z0-9_]+\\s*=")).match(value).hasMatch())
        return qtTrId("metadata.advanced.embedded_field");
    if (key == QLatin1String("whole_time_signature") && !miacode::simai::parseTimeSignatureText(text, nullptr, nullptr))
        return qtTrId("metadata.reference.invalid_meter");
    if (key == QLatin1String("clock_count")) {
        bool ok = false;
        const int count = text.toInt(&ok);
        if (!ok || count < 0 || !QRegularExpression(QStringLiteral("^[0-9]+$")).match(text).hasMatch())
            return qtTrId("metadata.reference.invalid_clock");
    }
    if (key == QLatin1String("create_date")) {
        if (!QRegularExpression(QStringLiteral("^[0-9]{8}$")).match(text).hasMatch()
            || !QDate::fromString(text, QStringLiteral("yyyyMMdd")).isValid())
            return qtTrId("metadata.advanced.invalid_date");
    }
    if (key == QLatin1String("videourl")) {
        const QUrl url(text, QUrl::StrictMode);
        if (!url.isValid() || url.host().isEmpty()
            || (url.scheme() != QLatin1String("https") && url.scheme() != QLatin1String("http")))
            return qtTrId("metadata.advanced.invalid_url");
    }
    if (key == QLatin1String("artistid") || key == QLatin1String("shortid") || key == QLatin1String("genreid")
        || key.startsWith(QLatin1String("desid_"))) {
        const QString pattern = key.startsWith(QLatin1String("desid_"))
            ? QStringLiteral("^[0-9]+(?:\\s*,\\s*[0-9]+)*$") : QStringLiteral("^[0-9]+$");
        if (!QRegularExpression(pattern).match(text).hasMatch()) return qtTrId("metadata.advanced.invalid_id");
    }
    const bool numeric = key == QLatin1String("wholebpm") || key == QLatin1String("demo_seek")
        || key == QLatin1String("demo_len") || key == QLatin1String("seek") || key == QLatin1String("wait")
        || key.startsWith(QLatin1String("level_constant_"));
    if (numeric) {
        bool valid = false;
        const double number = text.toDouble(&valid);
        const bool positive = key == QLatin1String("wholebpm") || key == QLatin1String("demo_len")
            || key.startsWith(QLatin1String("level_constant_"));
        if (!valid || !std::isfinite(number) || number < 0.0 || (positive && number == 0.0))
            return qtTrId(positive ? "metadata.advanced.positive_number" : "metadata.advanced.nonnegative_number");
    }
    return {};
}

QStringList conflictingKeys(const QString& source)
{
    QHash<QString, QString> values;
    QStringList conflicts;
    for (const auto& field : SimaiDocument::parseRawFields(source)) {
        const QString key = field.key.toLower();
        if (values.contains(key) && values.value(key) != field.value && !conflicts.contains(key)) conflicts.append(key);
        values.insert(key, field.value);
    }
    return conflicts;
}
} // namespace miacode::metadata
