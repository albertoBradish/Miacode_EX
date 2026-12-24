#pragma once

#include "media_tools/zip_export/ChartZipPackager.h"
#include <QVariantMap>

class QDateTime;
class SimaiDocument;

namespace miacode::library {
QVariantMap chartZipOptions(bool normalizeDefault, bool hasPv);
void saveChartZipOptions(const QVariantMap& options, bool includedPv);
zip_export::ChartZipResult exportChartZip(zip_export::ChartZipInput input, const QVariantMap& options,
    const zip_export::ChartZipProgressFn& progress = {});
QString handOrderArchiveStem(const SimaiDocument& document, int difficultyId);
zip_export::ChartZipResult exportHandOrderZip(SimaiDocument document, int difficultyId,
    const QString& chartPath, const QString& outputZipPath, const QString& designer,
    const QDateTime& localTime, const zip_export::ChartZipProgressFn& progress = {});
}
